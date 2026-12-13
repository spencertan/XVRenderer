#include "NullDevice.hpp"

#include "rhi/Validation.hpp"

#include <algorithm>
#include <format>

namespace XV::RHI::Null
{

// All methods lock the device mutex (recursive) because handle resolution
// reads the device pools. Recording itself is single-threaded per list.

void NullCommandList::Reset( QueueType queue )
{
  m_queue = queue;
  m_recording = true;
  m_errors = 0;
  m_inPass = false;
  m_passColorFormats.clear();
  m_passDepthFormat = Format::Undefined;
  m_passSampleCount = 1;
  m_computePipeline = {};
  ResetPassState();
  m_labelDepth = 0;
  m_textureStates.clear();
  m_bufferStates.clear();
  m_usedBuffers.clear();
  m_usedTextures.clear();
  m_usedPipelines.clear();
  m_usedBindGroups.clear();
  m_commands.clear();
}

void NullCommandList::ResetPassState()
{
  // Graphics state is per render pass (Metal encoder semantics).
  m_graphicsPipeline = {};
  m_bindGroups.fill( {} );
  m_indexBufferBound = false;
}

bool NullCommandList::Check( bool condition, std::string_view command, std::string_view message )
{
  if ( !condition )
  {
    ++m_errors;
    m_device.Report( MessageSeverity::Error, std::format( "{}: {} (command list #{})", command, message, m_id ) );
  }
  return condition;
}

bool NullCommandList::CheckRecording( std::string_view command )
{
  if ( !m_recording )
  {
    // Not counted on the list: it is no longer live. Still a device error.
    m_device.Report( MessageSeverity::Error,
                     std::format( "{}: command list #{} is not recording (used after Submit?)", command, m_id ) );
    return false;
  }
  return true;
}

ResourceState NullCommandList::CurrentState( TextureHandle texture, ResourceState global ) const
{
  const auto it = m_textureStates.find( texture.Pack() );
  return it != m_textureStates.end() ? it->second : global;
}

ResourceState NullCommandList::CurrentState( BufferHandle buffer, ResourceState global ) const
{
  const auto it = m_bufferStates.find( buffer.Pack() );
  return it != m_bufferStates.end() ? it->second : global;
}

// ---------------------------------------------------------------------------
// Synchronisation
// ---------------------------------------------------------------------------

void NullCommandList::Barrier( std::span<const BufferBarrier> buffers, std::span<const TextureBarrier> textures )
{
  constexpr std::string_view cmd = "Barrier";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( !m_inPass, cmd, "barriers are not allowed inside a render pass" );

  for ( const BufferBarrier &barrier : buffers )
  {
    const NullBuffer *buffer = m_device.FindBuffer( barrier.buffer );
    if ( !Check( buffer != nullptr, cmd, "invalid or destroyed buffer" ) )
      continue;
    m_usedBuffers.push_back( barrier.buffer );
    Check( barrier.after != ResourceState::Undefined, cmd, "cannot transition a buffer into Undefined" );
    Check( Detail::IsValidStateCombination( barrier.before ) && Detail::IsValidStateCombination( barrier.after ), cmd,
           "write states (Common, UnorderedAccess, CopyDst, ...) cannot be combined with other states" );
    Check( Detail::IsStateAllowed( barrier.after, buffer->desc.usage ), cmd,
           std::format( "buffer '{}' cannot enter state {} with its usage flags", buffer->name,
                        Detail::ToString( barrier.after ) ) );
    const ResourceState current = CurrentState( barrier.buffer, buffer->state );
    if ( barrier.before != ResourceState::Undefined && current != ResourceState::Common )
      Check( current == barrier.before, cmd,
             std::format( "buffer '{}': before={} but tracked state is {}", buffer->name,
                          Detail::ToString( barrier.before ), Detail::ToString( current ) ) );
    m_bufferStates[barrier.buffer.Pack()] = barrier.after;
  }

  for ( const TextureBarrier &barrier : textures )
  {
    const NullTexture *texture = m_device.FindTexture( barrier.texture );
    if ( !Check( texture != nullptr, cmd, "invalid or destroyed texture" ) )
      continue;
    m_usedTextures.push_back( barrier.texture );
    Check( barrier.after != ResourceState::Undefined, cmd, "cannot transition a texture into Undefined" );
    Check( Detail::IsValidStateCombination( barrier.before ) && Detail::IsValidStateCombination( barrier.after ), cmd,
           "write states (RenderTarget, DepthWrite, CopyDst, Present, ...) cannot be combined with other states" );
    Check( Detail::IsStateAllowed( barrier.after, texture->desc.usage ), cmd,
           std::format( "texture '{}' cannot enter state {} with its usage flags", texture->name,
                        Detail::ToString( barrier.after ) ) );
    const bool wholeResource = barrier.range.baseMip == 0 && barrier.range.baseLayer == 0 &&
                               barrier.range.mipCount == SubresourceRange::Remaining &&
                               barrier.range.layerCount == SubresourceRange::Remaining;
    if ( !wholeResource )
      continue; // Null tracks whole-resource state only; partial ranges are not checked.
    const ResourceState current = CurrentState( barrier.texture, texture->state );
    if ( barrier.before != ResourceState::Undefined )
      Check( current == barrier.before, cmd,
             std::format( "texture '{}': before={} but tracked state is {}", texture->name,
                          Detail::ToString( barrier.before ), Detail::ToString( current ) ) );
    m_textureStates[barrier.texture.Pack()] = barrier.after;
  }

  m_commands.emplace_back( Cmd::Barrier{ { buffers.begin(), buffers.end() }, { textures.begin(), textures.end() } } );
}

// ---------------------------------------------------------------------------
// Render passes
// ---------------------------------------------------------------------------

void NullCommandList::BeginRenderPass( const RenderPassDesc &desc )
{
  constexpr std::string_view cmd = "BeginRenderPass";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( !m_inPass, cmd, "render passes cannot be nested" );
  Check( m_queue == QueueType::Graphics, cmd, "render passes require a graphics command list" );
  Check( !desc.colorAttachments.empty() || desc.depthStencil.has_value(), cmd, "a pass needs at least one attachment" );
  Check( desc.colorAttachments.size() <= Limits::MaxColorAttachments, cmd, "too many colour attachments" );

  Cmd::BeginRenderPass record;
  record.name = std::string( desc.debugName );
  m_passColorFormats.clear();
  m_passDepthFormat = Format::Undefined;
  m_passSampleCount = 0;
  std::optional<Extent2D> extent;

  const auto checkExtent = [&]( const NullTexture &texture, u32 mip )
  {
    const Extent2D mipExtent{ std::max( 1u, texture.desc.extent.width >> mip ),
                              std::max( 1u, texture.desc.extent.height >> mip ) };
    if ( !extent )
      extent = mipExtent;
    Check( *extent == mipExtent, cmd, std::format( "attachment '{}' extent differs from the pass", texture.name ) );
    if ( m_passSampleCount == 0 )
      m_passSampleCount = texture.desc.sampleCount;
    Check( m_passSampleCount == texture.desc.sampleCount, cmd,
           std::format( "attachment '{}' sample count differs from the pass", texture.name ) );
  };

  for ( const ColorAttachment &attachment : desc.colorAttachments )
  {
    const NullTexture *texture = m_device.FindTexture( attachment.texture );
    if ( !Check( texture != nullptr, cmd, "invalid or destroyed colour attachment" ) )
      continue;
    m_usedTextures.push_back( attachment.texture );
    record.colorAttachments.push_back( attachment.texture );
    m_passColorFormats.push_back( texture->desc.format );
    Check( HasAny( texture->desc.usage, TextureUsage::RenderTarget ), cmd,
           std::format( "'{}' lacks RenderTarget usage", texture->name ) );
    Check( attachment.mipLevel < texture->desc.mipLevels && attachment.arrayLayer < texture->desc.arrayLayers, cmd,
           std::format( "'{}' mip/layer out of range", texture->name ) );
    Check( CurrentState( attachment.texture, texture->state ) == ResourceState::RenderTarget, cmd,
           std::format( "'{}' must be in RenderTarget state (add a barrier)", texture->name ) );
    checkExtent( *texture, attachment.mipLevel );

    if ( attachment.resolveTarget.IsValid() )
    {
      const NullTexture *resolve = m_device.FindTexture( attachment.resolveTarget );
      if ( Check( resolve != nullptr, cmd, "invalid or destroyed resolve target" ) )
      {
        m_usedTextures.push_back( attachment.resolveTarget );
        Check( texture->desc.sampleCount > 1 && resolve->desc.sampleCount == 1, cmd,
               "resolve requires a multisampled attachment and a single-sampled target" );
        Check( resolve->desc.format == texture->desc.format, cmd, "resolve target format must match" );
        const ResourceState resolveState = CurrentState( attachment.resolveTarget, resolve->state );
        Check( resolveState == ResourceState::ResolveDst || resolveState == ResourceState::RenderTarget, cmd,
               std::format( "resolve target '{}' must be in ResolveDst or RenderTarget state", resolve->name ) );
      }
    }
  }

  if ( desc.depthStencil )
  {
    const DepthStencilAttachment &attachment = *desc.depthStencil;
    const NullTexture *texture = m_device.FindTexture( attachment.texture );
    if ( Check( texture != nullptr, cmd, "invalid or destroyed depth attachment" ) )
    {
      m_usedTextures.push_back( attachment.texture );
      record.depthAttachment = attachment.texture;
      m_passDepthFormat = texture->desc.format;
      Check( HasAny( texture->desc.usage, TextureUsage::DepthStencil ), cmd,
             std::format( "'{}' lacks DepthStencil usage", texture->name ) );
      const ResourceState expected = attachment.readOnly ? ResourceState::DepthRead : ResourceState::DepthWrite;
      Check( CurrentState( attachment.texture, texture->state ) == expected, cmd,
             std::format( "depth attachment '{}' must be in {} state", texture->name, Detail::ToString( expected ) ) );
      checkExtent( *texture, 0 );
    }
  }

  if ( m_passSampleCount == 0 )
    m_passSampleCount = 1;
  record.extent = extent.value_or( Extent2D{} );
  if ( desc.renderArea )
  {
    const Rect2D &area = *desc.renderArea;
    Check( area.offset.x >= 0 && area.offset.y >= 0 &&
               static_cast<u64>( area.offset.x ) + area.extent.width <= record.extent.width &&
               static_cast<u64>( area.offset.y ) + area.extent.height <= record.extent.height,
           cmd, "renderArea exceeds the attachment extent" );
  }

  m_inPass = true;
  ResetPassState();
  const Extent2D passExtent = record.extent;
  m_commands.emplace_back( std::move( record ) );

  // Default dynamic state: full render area (documented RHI behaviour).
  const Rect2D area = desc.renderArea.value_or( Rect2D{ {}, passExtent } );
  m_commands.emplace_back( Cmd::SetViewport{
      Viewport{ static_cast<f32>( area.offset.x ), static_cast<f32>( area.offset.y ),
                static_cast<f32>( area.extent.width ), static_cast<f32>( area.extent.height ), 0.0f, 1.0f } } );
  m_commands.emplace_back( Cmd::SetScissor{ area } );
}

void NullCommandList::EndRenderPass()
{
  constexpr std::string_view cmd = "EndRenderPass";
  if ( !CheckRecording( cmd ) )
    return;
  if ( Check( m_inPass, cmd, "no render pass is active" ) )
  {
    m_inPass = false;
    ResetPassState();
    m_commands.emplace_back( Cmd::EndRenderPass{} );
  }
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

void NullCommandList::SetPipeline( PipelineHandle handle )
{
  constexpr std::string_view cmd = "SetPipeline";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  const NullPipeline *pipeline = m_device.FindPipeline( handle );
  if ( !Check( pipeline != nullptr, cmd, "invalid or destroyed pipeline" ) )
    return;
  m_usedPipelines.push_back( handle );

  if ( pipeline->isCompute )
  {
    Check( !m_inPass, cmd,
           std::format( "compute pipeline '{}' cannot be bound inside a render pass", pipeline->name ) );
    m_computePipeline = handle;
  }
  else
  {
    if ( !Check( m_inPass, cmd,
                 std::format( "graphics pipeline '{}' must be bound inside a render pass", pipeline->name ) ) )
      return;
    Check(
        pipeline->colorFormats == m_passColorFormats && pipeline->depthFormat == m_passDepthFormat &&
            pipeline->sampleCount == m_passSampleCount,
        cmd,
        std::format( "pipeline '{}' attachment formats/sample count do not match the render pass", pipeline->name ) );
    m_graphicsPipeline = handle;
  }
  m_commands.emplace_back( Cmd::SetPipeline{ handle } );
}

void NullCommandList::SetBindGroup( u32 set, BindGroupHandle handle, std::span<const u32> dynamicOffsets )
{
  constexpr std::string_view cmd = "SetBindGroup";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  if ( !Check( set < Limits::MaxBindGroups, cmd,
               std::format( "set {} exceeds the budget of {} bind groups", set, Limits::MaxBindGroups ) ) )
    return;
  const NullBindGroup *group = m_device.FindBindGroup( handle );
  if ( !Check( group != nullptr, cmd, "invalid or destroyed bind group" ) )
    return;
  m_usedBindGroups.push_back( handle );

  if ( const NullBindGroupLayout *layout = m_device.FindBindGroupLayout( group->layout ) )
  {
    Check( dynamicOffsets.size() == layout->dynamicBufferCount, cmd,
           std::format( "bind group '{}' needs {} dynamic offsets, got {}", group->name, layout->dynamicBufferCount,
                        dynamicOffsets.size() ) );
  }

  const PipelineHandle bound = m_inPass ? m_graphicsPipeline : m_computePipeline;
  if ( const NullPipeline *pipeline = m_device.FindPipeline( bound ) )
  {
    if ( Check( set < pipeline->layouts.size(), cmd,
                std::format( "pipeline '{}' has no bind group at set {}", pipeline->name, set ) ) )
      Check( pipeline->layouts[set] == group->layout, cmd,
             std::format( "bind group '{}' layout does not match pipeline '{}' set {}", group->name, pipeline->name,
                          set ) );
  }
  m_bindGroups[set] = handle;
  m_commands.emplace_back( Cmd::SetBindGroup{ set, handle, { dynamicOffsets.begin(), dynamicOffsets.end() } } );
}

void NullCommandList::PushConstants( std::span<const std::byte> data, u32 offset )
{
  constexpr std::string_view cmd = "PushConstants";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  const u64 end = static_cast<u64>( offset ) + data.size();
  Check( end <= Limits::MaxPushConstantSize, cmd,
         std::format( "range [{}, {}) exceeds {} bytes", offset, end, Limits::MaxPushConstantSize ) );
  Check( offset % 4 == 0 && data.size() % 4 == 0, cmd, "offset and size must be multiples of 4" );
  const PipelineHandle bound = m_inPass ? m_graphicsPipeline : m_computePipeline;
  const NullPipeline *pipeline = m_device.FindPipeline( bound );
  if ( Check( pipeline != nullptr, cmd, "no pipeline bound" ) )
    Check( end <= pipeline->pushConstantSize, cmd,
           std::format( "range exceeds pipeline '{}' push constant size {}", pipeline->name,
                        pipeline->pushConstantSize ) );
  m_commands.emplace_back( Cmd::PushConstants{ offset, { data.begin(), data.end() } } );
}

void NullCommandList::SetViewport( const Viewport &viewport )
{
  constexpr std::string_view cmd = "SetViewport";
  if ( !CheckRecording( cmd ) )
    return;
  Check( m_inPass, cmd, "only valid inside a render pass" );
  Check( viewport.width > 0.0f && viewport.height > 0.0f, cmd, "width and height must be positive" );
  Check( viewport.minDepth >= 0.0f && viewport.maxDepth <= 1.0f, cmd, "depth range must lie in [0, 1]" );
  m_commands.emplace_back( Cmd::SetViewport{ viewport } );
}

void NullCommandList::SetScissor( const Rect2D &scissor )
{
  constexpr std::string_view cmd = "SetScissor";
  if ( !CheckRecording( cmd ) )
    return;
  Check( m_inPass, cmd, "only valid inside a render pass" );
  Check( scissor.offset.x >= 0 && scissor.offset.y >= 0, cmd, "offset must be non-negative" );
  m_commands.emplace_back( Cmd::SetScissor{ scissor } );
}

void NullCommandList::SetVertexBuffers( u32 firstBinding, std::span<const BufferBinding> buffers )
{
  constexpr std::string_view cmd = "SetVertexBuffers";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( m_inPass, cmd, "only valid inside a render pass" );
  Check( firstBinding + buffers.size() <= Limits::MaxVertexBuffers, cmd, "binding range exceeds the budget" );
  for ( const BufferBinding &binding : buffers )
  {
    const NullBuffer *buffer = m_device.FindBuffer( binding.buffer );
    if ( !Check( buffer != nullptr, cmd, "invalid or destroyed vertex buffer" ) )
      continue;
    m_usedBuffers.push_back( binding.buffer );
    Check( HasAny( buffer->desc.usage, BufferUsage::Vertex ), cmd,
           std::format( "'{}' lacks Vertex usage", buffer->name ) );
    Check( binding.offset < buffer->desc.size, cmd, "offset beyond buffer end" );
  }
  m_commands.emplace_back( Cmd::SetVertexBuffers{ firstBinding, { buffers.begin(), buffers.end() } } );
}

void NullCommandList::SetIndexBuffer( BufferBinding binding, IndexType type )
{
  constexpr std::string_view cmd = "SetIndexBuffer";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( m_inPass, cmd, "only valid inside a render pass" );
  const NullBuffer *buffer = m_device.FindBuffer( binding.buffer );
  if ( !Check( buffer != nullptr, cmd, "invalid or destroyed index buffer" ) )
    return;
  m_usedBuffers.push_back( binding.buffer );
  Check( HasAny( buffer->desc.usage, BufferUsage::Index ), cmd, std::format( "'{}' lacks Index usage", buffer->name ) );
  const u64 alignment = type == IndexType::UInt16 ? 2 : 4;
  Check( binding.offset % alignment == 0, cmd, "offset must be aligned to the index size" );
  m_indexBufferBound = true;
  m_commands.emplace_back( Cmd::SetIndexBuffer{ binding, type } );
}

// ---------------------------------------------------------------------------
// Work
// ---------------------------------------------------------------------------

namespace
{

template <typename List, typename Device>
bool CheckBindGroupsBound( List &&check, const Device &device, PipelineHandle pipelineHandle,
                           const std::array<BindGroupHandle, Limits::MaxBindGroups> &bound, std::string_view cmd )
{
  const NullPipeline *pipeline = device.FindPipeline( pipelineHandle );
  if ( !pipeline )
    return false;
  bool ok = true;
  for ( std::size_t set = 0; set < pipeline->layouts.size(); ++set )
  {
    ok = check( bound[set].IsValid(), cmd,
                std::format( "pipeline '{}' requires a bind group at set {}", pipeline->name, set ) ) &&
         ok;
  }
  return ok;
}

} // namespace

void NullCommandList::Draw( const DrawArgs &args )
{
  constexpr std::string_view cmd = "Draw";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  if ( Check( m_inPass, cmd, "draws are only valid inside a render pass" ) &&
       Check( m_device.FindPipeline( m_graphicsPipeline ) != nullptr, cmd,
              "no graphics pipeline bound in this render pass" ) )
  {
    CheckBindGroupsBound( [this]( bool c, std::string_view n, std::string_view m ) { return Check( c, n, m ); },
                          m_device, m_graphicsPipeline, m_bindGroups, cmd );
  }
  m_commands.emplace_back( Cmd::Draw{ args } );
}

void NullCommandList::DrawIndexed( const DrawIndexedArgs &args )
{
  constexpr std::string_view cmd = "DrawIndexed";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  if ( Check( m_inPass, cmd, "draws are only valid inside a render pass" ) &&
       Check( m_device.FindPipeline( m_graphicsPipeline ) != nullptr, cmd,
              "no graphics pipeline bound in this render pass" ) )
  {
    Check( m_indexBufferBound, cmd, "no index buffer bound in this render pass" );
    CheckBindGroupsBound( [this]( bool c, std::string_view n, std::string_view m ) { return Check( c, n, m ); },
                          m_device, m_graphicsPipeline, m_bindGroups, cmd );
  }
  m_commands.emplace_back( Cmd::DrawIndexed{ args } );
}

void NullCommandList::Dispatch( u32 groupsX, u32 groupsY, u32 groupsZ )
{
  constexpr std::string_view cmd = "Dispatch";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( !m_inPass, cmd, "dispatches are not allowed inside a render pass" );
  Check( m_queue != QueueType::Transfer, cmd, "dispatch on a transfer command list" );
  if ( Check( m_device.FindPipeline( m_computePipeline ) != nullptr, cmd, "no compute pipeline bound" ) )
    CheckBindGroupsBound( [this]( bool c, std::string_view n, std::string_view m ) { return Check( c, n, m ); },
                          m_device, m_computePipeline, m_bindGroups, cmd );
  Check( groupsX > 0 && groupsY > 0 && groupsZ > 0, cmd, "group counts must be > 0" );
  m_commands.emplace_back( Cmd::Dispatch{ groupsX, groupsY, groupsZ } );
}

// ---------------------------------------------------------------------------
// Transfers
// ---------------------------------------------------------------------------

void NullCommandList::CopyBuffer( BufferHandle srcHandle, BufferHandle dstHandle,
                                  std::span<const BufferCopyRegion> regions )
{
  constexpr std::string_view cmd = "CopyBuffer";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( !m_inPass, cmd, "copies are not allowed inside a render pass" );
  const NullBuffer *src = m_device.FindBuffer( srcHandle );
  const NullBuffer *dst = m_device.FindBuffer( dstHandle );
  if ( Check( src != nullptr && dst != nullptr, cmd, "invalid or destroyed buffer" ) )
  {
    m_usedBuffers.push_back( srcHandle );
    m_usedBuffers.push_back( dstHandle );
    Check( HasAny( src->desc.usage, BufferUsage::CopySrc ), cmd, std::format( "'{}' lacks CopySrc usage", src->name ) );
    Check( HasAny( dst->desc.usage, BufferUsage::CopyDst ), cmd, std::format( "'{}' lacks CopyDst usage", dst->name ) );
    for ( const BufferCopyRegion &region : regions )
    {
      Check( region.size > 0 && region.srcOffset + region.size <= src->desc.size &&
                 region.dstOffset + region.size <= dst->desc.size,
             cmd, "copy region out of bounds" );
    }
  }
  m_commands.emplace_back( Cmd::CopyBuffer{ srcHandle, dstHandle, { regions.begin(), regions.end() } } );
}

void NullCommandList::CopyBufferToTexture( BufferHandle srcHandle, TextureHandle dstHandle,
                                           std::span<const BufferTextureCopyRegion> regions )
{
  constexpr std::string_view cmd = "CopyBufferToTexture";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( !m_inPass, cmd, "copies are not allowed inside a render pass" );
  const NullBuffer *src = m_device.FindBuffer( srcHandle );
  const NullTexture *dst = m_device.FindTexture( dstHandle );
  if ( Check( src != nullptr && dst != nullptr, cmd, "invalid or destroyed resource" ) )
  {
    m_usedBuffers.push_back( srcHandle );
    m_usedTextures.push_back( dstHandle );
    Check( HasAny( src->desc.usage, BufferUsage::CopySrc ), cmd, std::format( "'{}' lacks CopySrc usage", src->name ) );
    Check( HasAny( dst->desc.usage, TextureUsage::CopyDst ), cmd,
           std::format( "'{}' lacks CopyDst usage", dst->name ) );
    Check( CurrentState( dstHandle, dst->state ) == ResourceState::CopyDst, cmd,
           std::format( "'{}' must be in CopyDst state", dst->name ) );
    Check( !regions.empty(), cmd, "no copy regions" );
    for ( const BufferTextureCopyRegion &region : regions )
    {
      if ( auto valid = Detail::ValidateBufferTextureCopy( src->desc, dst->desc, region ); !valid )
        Check( false, cmd, std::format( "'{}': {}", dst->name, valid.error() ) );
    }
  }
  m_commands.emplace_back( Cmd::CopyBufferToTexture{ srcHandle, dstHandle, { regions.begin(), regions.end() } } );
}

void NullCommandList::CopyTextureToBuffer( TextureHandle srcHandle, BufferHandle dstHandle,
                                           std::span<const BufferTextureCopyRegion> regions )
{
  constexpr std::string_view cmd = "CopyTextureToBuffer";
  if ( !CheckRecording( cmd ) )
    return;
  std::scoped_lock lock( m_device.Mutex() );
  Check( !m_inPass, cmd, "copies are not allowed inside a render pass" );
  const NullTexture *src = m_device.FindTexture( srcHandle );
  const NullBuffer *dst = m_device.FindBuffer( dstHandle );
  if ( Check( src != nullptr && dst != nullptr, cmd, "invalid or destroyed resource" ) )
  {
    m_usedTextures.push_back( srcHandle );
    m_usedBuffers.push_back( dstHandle );
    Check( HasAny( src->desc.usage, TextureUsage::CopySrc ), cmd,
           std::format( "'{}' lacks CopySrc usage", src->name ) );
    Check( HasAny( dst->desc.usage, BufferUsage::CopyDst ), cmd, std::format( "'{}' lacks CopyDst usage", dst->name ) );
    Check( src->desc.sampleCount == 1, cmd, std::format( "'{}' is multisampled; resolve it first", src->name ) );
    Check( CurrentState( srcHandle, src->state ) == ResourceState::CopySrc, cmd,
           std::format( "'{}' must be in CopySrc state", src->name ) );
    Check( !regions.empty(), cmd, "no copy regions" );
    for ( const BufferTextureCopyRegion &region : regions )
    {
      if ( auto valid = Detail::ValidateBufferTextureCopy( dst->desc, src->desc, region ); !valid )
        Check( false, cmd, std::format( "'{}': {}", src->name, valid.error() ) );
    }
  }
  m_commands.emplace_back( Cmd::CopyTextureToBuffer{ srcHandle, dstHandle, { regions.begin(), regions.end() } } );
}

// ---------------------------------------------------------------------------
// Debug labels
// ---------------------------------------------------------------------------

void NullCommandList::BeginDebugLabel( std::string_view name, const ClearColor & )
{
  if ( !CheckRecording( "BeginDebugLabel" ) )
    return;
  ++m_labelDepth;
  m_commands.emplace_back( Cmd::BeginDebugLabel{ std::string( name ) } );
}

void NullCommandList::EndDebugLabel()
{
  constexpr std::string_view cmd = "EndDebugLabel";
  if ( !CheckRecording( cmd ) )
    return;
  if ( Check( m_labelDepth > 0, cmd, "no debug label is open" ) )
  {
    --m_labelDepth;
    m_commands.emplace_back( Cmd::EndDebugLabel{} );
  }
}

// ---------------------------------------------------------------------------
// Submission checks
// ---------------------------------------------------------------------------

bool NullCommandList::ValidateForSubmit()
{
  constexpr std::string_view cmd = "Submit";
  Check( !m_inPass, cmd, "command list has an unterminated render pass" );
  Check( m_labelDepth == 0, cmd, "command list has unbalanced debug labels" );

  for ( BufferHandle handle : m_usedBuffers )
    Check( m_device.FindBuffer( handle ) != nullptr, cmd, "a referenced buffer was destroyed before submission" );
  for ( TextureHandle handle : m_usedTextures )
    Check( m_device.FindTexture( handle ) != nullptr, cmd, "a referenced texture was destroyed before submission" );
  for ( PipelineHandle handle : m_usedPipelines )
    Check( m_device.FindPipeline( handle ) != nullptr, cmd, "a referenced pipeline was destroyed before submission" );
  for ( BindGroupHandle handle : m_usedBindGroups )
    Check( m_device.FindBindGroup( handle ) != nullptr, cmd,
           "a referenced bind group was destroyed before submission" );

  return m_errors == 0;
}

} // namespace XV::RHI::Null
