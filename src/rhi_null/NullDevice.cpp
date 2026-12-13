#include "NullDevice.hpp"

#include "rhi/Validation.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <iterator>
#include <utility>

namespace XV::RHI::Null
{

namespace
{

constexpr std::string_view SeverityName( MessageSeverity severity ) noexcept
{
  switch ( severity )
  {
  case MessageSeverity::Info: return "info";
  case MessageSeverity::Warning: return "warning";
  case MessageSeverity::Error: return "error";
  }
  return "?";
}

} // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

std::expected<std::unique_ptr<NullDevice>, Error> CreateNullDevice( const DeviceDesc &desc )
{
  if ( desc.framesInFlight == 0 || desc.framesInFlight > Limits::MaxFramesInFlight )
    return std::unexpected( Error::InvalidArgument );
  return std::make_unique<NullDevice>( desc );
}

NullDevice::NullDevice( const DeviceDesc &desc ) : m_desc( desc )
{
  m_desc.backend = Backend::Null;
  m_caps.backend = Backend::Null;
  m_caps.deviceName = "XV Null Device";
  m_caps.driverInfo = "xv_rhi_null (validation + command log, no GPU)";
  m_caps.framesInFlight = desc.framesInFlight;
}

NullDevice::~NullDevice()
{
  WaitIdle();
  const DeviceStats stats = GetStats();
  if ( stats.LiveObjects() != 0 )
  {
    Report( MessageSeverity::Warning,
            std::format( "Device destroyed with {} live object(s): {} buffers, {} textures, {} samplers, {} shaders, "
                         "{} bind group layouts, {} bind groups, {} pipelines, {} swapchains",
                         stats.LiveObjects(), stats.liveBuffers, stats.liveTextures, stats.liveSamplers,
                         stats.liveShaders, stats.liveBindGroupLayouts, stats.liveBindGroups, stats.livePipelines,
                         stats.liveSwapchains ) );
  }
}

void NullDevice::Report( MessageSeverity severity, std::string_view message )
{
  {
    std::scoped_lock lock( m_mutex );
    if ( severity == MessageSeverity::Error )
      ++m_validationErrors;
    else if ( severity == MessageSeverity::Warning )
      ++m_validationWarnings;
  }

  if ( m_desc.messageCallback )
    m_desc.messageCallback( severity, message );
  else if ( severity != MessageSeverity::Info )
    std::fprintf( stderr, "[XV RHI Null] %.*s: %.*s\n", static_cast<int>( SeverityName( severity ).size() ),
                  SeverityName( severity ).data(), static_cast<int>( message.size() ), message.data() );
}

DeviceStats NullDevice::GetStats() const
{
  std::scoped_lock lock( m_mutex );
  DeviceStats stats;
  stats.liveBuffers = m_buffers.LiveCount();
  stats.liveTextures = m_textures.LiveCount() - SwapchainImageCount();
  stats.liveSamplers = m_samplers.LiveCount();
  stats.liveShaders = m_shaders.LiveCount();
  stats.liveBindGroupLayouts = m_bindGroupLayouts.LiveCount();
  stats.liveBindGroups = m_bindGroups.LiveCount();
  stats.livePipelines = m_pipelines.LiveCount();
  stats.liveSwapchains = m_swapchains.LiveCount();
  stats.pendingDeletions = m_deletionQueue.Size();
  stats.submittedTicket = m_submitted;
  stats.completedTicket = m_completed;
  stats.validationErrors = m_validationErrors;
  stats.validationWarnings = m_validationWarnings;
  return stats;
}

u32 NullDevice::SwapchainImageCount() const
{
  u32 count = 0;
  auto &swapchains = const_cast<Detail::ResourcePool<SwapchainHandle, NullSwapchain> &>( m_swapchains );
  swapchains.ForEach( [&]( SwapchainHandle, NullSwapchain &swapchain )
                      { count += static_cast<u32>( swapchain.images.size() ); } );
  return count;
}

// ---------------------------------------------------------------------------
// Resource creation
// ---------------------------------------------------------------------------

std::expected<BufferHandle, Error> NullDevice::CreateBuffer( const BufferDesc &desc,
                                                             std::span<const std::byte> initialData )
{
  if ( auto valid = Detail::ValidateBufferDesc( desc, initialData.size() ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  NullBuffer buffer;
  buffer.desc = desc;
  buffer.desc.debugName = {};
  buffer.name = std::string( desc.debugName );
  buffer.storage.resize( static_cast<std::size_t>( desc.size ) );
  if ( !initialData.empty() )
    std::memcpy( buffer.storage.data(), initialData.data(), initialData.size() );
  buffer.state = ResourceState::Common;

  std::scoped_lock lock( m_mutex );
  return m_buffers.Insert( std::move( buffer ) );
}

std::expected<TextureHandle, Error> NullDevice::CreateTexture( const TextureDesc &desc )
{
  if ( auto valid = Detail::ValidateTextureDesc( desc, m_caps.limits ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  NullTexture texture;
  texture.desc = desc;
  texture.desc.debugName = {};
  texture.name = std::string( desc.debugName );
  texture.state = ResourceState::Undefined;

  std::scoped_lock lock( m_mutex );
  return m_textures.Insert( std::move( texture ) );
}

std::expected<SamplerHandle, Error> NullDevice::CreateSampler( const SamplerDesc &desc )
{
  if ( auto valid = Detail::ValidateSamplerDesc( desc ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }
  NullSampler sampler{ desc, std::string( desc.debugName ) };
  sampler.desc.debugName = {};

  std::scoped_lock lock( m_mutex );
  return m_samplers.Insert( std::move( sampler ) );
}

std::expected<ShaderHandle, Error> NullDevice::CreateShader( const ShaderDesc &desc )
{
  if ( auto valid = Detail::ValidateShaderDesc( desc ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }
  NullShader shader;
  shader.stage = desc.stage;
  shader.entryPoint = std::string( desc.entryPoint );
  shader.code.assign( desc.code.begin(), desc.code.end() );
  shader.name = std::string( desc.debugName );

  std::scoped_lock lock( m_mutex );
  return m_shaders.Insert( std::move( shader ) );
}

std::expected<BindGroupLayoutHandle, Error> NullDevice::CreateBindGroupLayout( const BindGroupLayoutDesc &desc )
{
  if ( auto valid = Detail::ValidateBindGroupLayoutDesc( desc ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }
  // A single layout must itself fit the per-stage budget.
  const std::span<const BindGroupLayoutEntry> sets[] = { desc.entries };
  if ( auto budget = Detail::ValidateBindingBudget( sets, 0, m_caps.limits ); !budget )
  {
    Report( MessageSeverity::Error, std::format( "BindGroupLayout '{}': {}", desc.debugName, budget.error() ) );
    return std::unexpected( Error::InvalidArgument );
  }

  NullBindGroupLayout layout;
  layout.entries.assign( desc.entries.begin(), desc.entries.end() );
  std::ranges::sort( layout.entries, {}, &BindGroupLayoutEntry::binding );
  for ( const BindGroupLayoutEntry &entry : layout.entries )
  {
    if ( entry.type == BindingType::DynamicUniformBuffer )
      layout.dynamicBufferCount += entry.count;
  }
  layout.name = std::string( desc.debugName );

  std::scoped_lock lock( m_mutex );
  return m_bindGroupLayouts.Insert( std::move( layout ) );
}

std::expected<BindGroupHandle, Error> NullDevice::CreateBindGroup( const BindGroupDesc &desc )
{
  std::scoped_lock lock( m_mutex );
  const NullBindGroupLayout *layout = m_bindGroupLayouts.Get( desc.layout );
  if ( !layout )
  {
    Report( MessageSeverity::Error, std::format( "BindGroup '{}': invalid or destroyed layout", desc.debugName ) );
    return std::unexpected( Error::InvalidHandle );
  }

  for ( const BindGroupEntry &entry : desc.entries )
  {
    const auto it = std::ranges::find( layout->entries, entry.binding, &BindGroupLayoutEntry::binding );
    if ( it == layout->entries.end() )
    {
      Report( MessageSeverity::Error, std::format( "BindGroup '{}': binding {} is not in layout '{}'", desc.debugName,
                                                   entry.binding, layout->name ) );
      return std::unexpected( Error::InvalidArgument );
    }
    if ( entry.arrayElement >= it->count )
    {
      Report( MessageSeverity::Error, std::format( "BindGroup '{}': binding {} element {} out of range", desc.debugName,
                                                   entry.binding, entry.arrayElement ) );
      return std::unexpected( Error::InvalidArgument );
    }

    const auto mismatch = [&]( std::string_view expected )
    {
      Report( MessageSeverity::Error,
              std::format( "BindGroup '{}': binding {} expects {}", desc.debugName, entry.binding, expected ) );
      return std::unexpected( Error::InvalidArgument );
    };

    switch ( it->type )
    {
    case BindingType::UniformBuffer:
    case BindingType::DynamicUniformBuffer:
    case BindingType::StorageBuffer:
    case BindingType::ReadOnlyStorageBuffer:
    {
      const NullBuffer *buffer = m_buffers.Get( entry.buffer );
      if ( !buffer || entry.texture.IsValid() || entry.sampler.IsValid() )
        return mismatch( "exactly one valid buffer" );
      const bool uniform = it->type == BindingType::UniformBuffer || it->type == BindingType::DynamicUniformBuffer;
      if ( !HasAny( buffer->desc.usage, uniform ? BufferUsage::Uniform : BufferUsage::Storage ) )
        return mismatch( uniform ? "a buffer with Uniform usage" : "a buffer with Storage usage" );
      const u64 size =
          entry.size == WholeSize ? buffer->desc.size - std::min( entry.offset, buffer->desc.size ) : entry.size;
      if ( entry.offset + size > buffer->desc.size || size == 0 )
        return mismatch( "a range inside the buffer" );
      break;
    }
    case BindingType::SampledTexture:
    case BindingType::StorageTexture:
    {
      const NullTexture *texture = m_textures.Get( entry.texture );
      if ( !texture || entry.buffer.IsValid() || entry.sampler.IsValid() )
        return mismatch( "exactly one valid texture" );
      const TextureUsage needed =
          it->type == BindingType::SampledTexture ? TextureUsage::Sampled : TextureUsage::Storage;
      if ( !HasAny( texture->desc.usage, needed ) )
        return mismatch( it->type == BindingType::SampledTexture ? "a texture with Sampled usage"
                                                                 : "a texture with Storage usage" );
      break;
    }
    case BindingType::Sampler:
      if ( !m_samplers.IsAlive( entry.sampler ) || entry.buffer.IsValid() || entry.texture.IsValid() )
        return mismatch( "exactly one valid sampler" );
      break;
    }
  }

  NullBindGroup group;
  group.layout = desc.layout;
  group.entries.assign( desc.entries.begin(), desc.entries.end() );
  group.name = std::string( desc.debugName );
  return m_bindGroups.Insert( std::move( group ) );
}

std::expected<PipelineHandle, Error> NullDevice::CreateGraphicsPipeline( const GraphicsPipelineDesc &desc )
{
  if ( auto valid = Detail::ValidateGraphicsPipelineDesc( desc, m_caps.limits ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  std::scoped_lock lock( m_mutex );
  const NullShader *vs = m_shaders.Get( desc.vertexShader );
  if ( !vs || vs->stage != ShaderStage::Vertex )
  {
    Report( MessageSeverity::Error,
            std::format( "Pipeline '{}': vertexShader is not a live vertex shader", desc.debugName ) );
    return std::unexpected( vs ? Error::InvalidArgument : Error::InvalidHandle );
  }
  if ( desc.fragmentShader.IsValid() )
  {
    const NullShader *fs = m_shaders.Get( desc.fragmentShader );
    if ( !fs || fs->stage != ShaderStage::Fragment )
    {
      Report( MessageSeverity::Error,
              std::format( "Pipeline '{}': fragmentShader is not a live fragment shader", desc.debugName ) );
      return std::unexpected( fs ? Error::InvalidArgument : Error::InvalidHandle );
    }
  }
  else if ( !desc.colorTargets.empty() )
  {
    Report( MessageSeverity::Error,
            std::format( "Pipeline '{}': colour targets require a fragment shader", desc.debugName ) );
    return std::unexpected( Error::InvalidArgument );
  }

  std::vector<std::span<const BindGroupLayoutEntry>> sets;
  for ( BindGroupLayoutHandle handle : desc.bindGroupLayouts )
  {
    const NullBindGroupLayout *layout = m_bindGroupLayouts.Get( handle );
    if ( !layout )
    {
      Report( MessageSeverity::Error, std::format( "Pipeline '{}': invalid bind group layout", desc.debugName ) );
      return std::unexpected( Error::InvalidHandle );
    }
    sets.emplace_back( layout->entries );
  }
  if ( auto budget = Detail::ValidateBindingBudget( sets, desc.pushConstantSize, m_caps.limits ); !budget )
  {
    Report( MessageSeverity::Error, std::format( "Pipeline '{}': {}", desc.debugName, budget.error() ) );
    return std::unexpected( Error::InvalidArgument );
  }

  NullPipeline pipeline;
  pipeline.isCompute = false;
  for ( const ColorTargetState &target : desc.colorTargets )
    pipeline.colorFormats.push_back( target.format );
  pipeline.depthFormat = desc.depthStencilFormat;
  pipeline.sampleCount = desc.sampleCount;
  pipeline.layouts.assign( desc.bindGroupLayouts.begin(), desc.bindGroupLayouts.end() );
  pipeline.pushConstantSize = desc.pushConstantSize;
  pipeline.name = std::string( desc.debugName );
  return m_pipelines.Insert( std::move( pipeline ) );
}

std::expected<PipelineHandle, Error> NullDevice::CreateComputePipeline( const ComputePipelineDesc &desc )
{
  std::scoped_lock lock( m_mutex );
  const NullShader *cs = m_shaders.Get( desc.computeShader );
  if ( !cs || cs->stage != ShaderStage::Compute )
  {
    Report( MessageSeverity::Error,
            std::format( "Pipeline '{}': computeShader is not a live compute shader", desc.debugName ) );
    return std::unexpected( cs ? Error::InvalidArgument : Error::InvalidHandle );
  }
  std::vector<std::span<const BindGroupLayoutEntry>> sets;
  for ( BindGroupLayoutHandle handle : desc.bindGroupLayouts )
  {
    const NullBindGroupLayout *layout = m_bindGroupLayouts.Get( handle );
    if ( !layout )
    {
      Report( MessageSeverity::Error, std::format( "Pipeline '{}': invalid bind group layout", desc.debugName ) );
      return std::unexpected( Error::InvalidHandle );
    }
    sets.emplace_back( layout->entries );
  }
  if ( auto budget = Detail::ValidateBindingBudget( sets, desc.pushConstantSize, m_caps.limits ); !budget )
  {
    Report( MessageSeverity::Error, std::format( "Pipeline '{}': {}", desc.debugName, budget.error() ) );
    return std::unexpected( Error::InvalidArgument );
  }

  NullPipeline pipeline;
  pipeline.isCompute = true;
  pipeline.layouts.assign( desc.bindGroupLayouts.begin(), desc.bindGroupLayouts.end() );
  pipeline.pushConstantSize = desc.pushConstantSize;
  pipeline.name = std::string( desc.debugName );
  return m_pipelines.Insert( std::move( pipeline ) );
}

// ---------------------------------------------------------------------------
// Destruction (deferred, ADR-004)
// ---------------------------------------------------------------------------

template <typename H, typename T>
void NullDevice::DestroyFrom( Detail::ResourcePool<H, T> &pool, H handle, std::string_view kind )
{
  if ( !handle.IsValid() )
    return;
  std::scoped_lock lock( m_mutex );
  std::optional<T> retired = pool.Remove( handle );
  if ( !retired )
  {
    Report( MessageSeverity::Error, std::format( "Destroy({}): handle {{{}, gen {}}} is stale or was already destroyed",
                                                 kind, handle.index, handle.generation ) );
    return;
  }
  // Every submission so far may reference the resource.
  m_deletionQueue.Push( m_submitted, RetiredResource{ std::move( *retired ) } );
}

void NullDevice::Destroy( BufferHandle handle )
{
  DestroyFrom( m_buffers, handle, "Buffer" );
}
void NullDevice::Destroy( SamplerHandle handle )
{
  DestroyFrom( m_samplers, handle, "Sampler" );
}
void NullDevice::Destroy( ShaderHandle handle )
{
  DestroyFrom( m_shaders, handle, "Shader" );
}
void NullDevice::Destroy( BindGroupLayoutHandle handle )
{
  DestroyFrom( m_bindGroupLayouts, handle, "BindGroupLayout" );
}
void NullDevice::Destroy( BindGroupHandle handle )
{
  DestroyFrom( m_bindGroups, handle, "BindGroup" );
}
void NullDevice::Destroy( PipelineHandle handle )
{
  DestroyFrom( m_pipelines, handle, "Pipeline" );
}

void NullDevice::Destroy( TextureHandle handle )
{
  std::scoped_lock lock( m_mutex );
  if ( const NullTexture *texture = m_textures.Get( handle ); texture && texture->owner.IsValid() )
  {
    Report( MessageSeverity::Error, "Destroy(Texture): swapchain images are owned by their swapchain" );
    return;
  }
  DestroyFrom( m_textures, handle, "Texture" );
}

void NullDevice::Destroy( SwapchainHandle handle )
{
  if ( !handle.IsValid() )
    return;
  std::scoped_lock lock( m_mutex );
  if ( m_inFrame && m_frameSwapchain == handle )
  {
    Report( MessageSeverity::Error, "Destroy(Swapchain): swapchain is in use by the current frame" );
    return;
  }
  std::optional<NullSwapchain> retired = m_swapchains.Remove( handle );
  if ( !retired )
  {
    Report( MessageSeverity::Error, "Destroy(Swapchain): handle is stale or was already destroyed" );
    return;
  }
  for ( TextureHandle image : retired->images )
  {
    if ( std::optional<NullTexture> texture = m_textures.Remove( image ) )
      m_deletionQueue.Push( m_submitted, RetiredResource{ std::move( *texture ) } );
  }
  retired->images.clear();
  m_deletionQueue.Push( m_submitted, RetiredResource{ std::move( *retired ) } );
}

void NullDevice::DrainDeletions()
{
  m_deletionQueue.Drain( m_completed,
                         []( RetiredResource & )
                         {
                           // Null backend: dropping the payload frees its CPU storage.
                         } );
}

// ---------------------------------------------------------------------------
// Host access
// ---------------------------------------------------------------------------

std::expected<std::span<std::byte>, Error> NullDevice::MapBuffer( BufferHandle handle )
{
  std::scoped_lock lock( m_mutex );
  NullBuffer *buffer = m_buffers.Get( handle );
  if ( !buffer )
  {
    Report( MessageSeverity::Error, "MapBuffer: invalid or destroyed buffer" );
    return std::unexpected( Error::InvalidHandle );
  }
  if ( !IsHostVisible( buffer->desc.memory ) )
  {
    Report( MessageSeverity::Error,
            std::format( "MapBuffer: buffer '{}' is GpuOnly; use an Upload buffer and CopyBuffer", buffer->name ) );
    return std::unexpected( Error::InvalidUsage );
  }
  return std::span<std::byte>( buffer->storage );
}

std::expected<TextureDesc, Error> NullDevice::GetTextureDesc( TextureHandle handle ) const
{
  std::scoped_lock lock( m_mutex );
  const NullTexture *texture = m_textures.Get( handle );
  if ( !texture )
    return std::unexpected( Error::InvalidHandle );
  return texture->desc;
}

std::expected<ResourceState, Error> NullDevice::GetResourceState( TextureHandle handle ) const
{
  std::scoped_lock lock( m_mutex );
  const NullTexture *texture = m_textures.Get( handle );
  if ( !texture )
    return std::unexpected( Error::InvalidHandle );
  return texture->state;
}

std::expected<ResourceState, Error> NullDevice::GetResourceState( BufferHandle handle ) const
{
  std::scoped_lock lock( m_mutex );
  const NullBuffer *buffer = m_buffers.Get( handle );
  if ( !buffer )
    return std::unexpected( Error::InvalidHandle );
  return buffer->state;
}

// ---------------------------------------------------------------------------
// Swapchain & frames
// ---------------------------------------------------------------------------

std::expected<void, Error> NullDevice::CreateSwapchainImages( SwapchainHandle owner, NullSwapchain &swapchain )
{
  swapchain.images.clear();
  for ( u32 i = 0; i < swapchain.desc.imageCount; ++i )
  {
    NullTexture image;
    image.desc.dimension = TextureDimension::Texture2D;
    image.desc.format = swapchain.desc.format;
    image.desc.extent = Extent3D{ swapchain.desc.extent.width, swapchain.desc.extent.height, 1 };
    image.desc.usage = TextureUsage::RenderTarget | TextureUsage::CopyDst | TextureUsage::Present;
    image.name = std::format( "{} [image {}]", swapchain.name, i );
    image.state = ResourceState::Undefined;
    image.owner = owner;
    swapchain.images.push_back( m_textures.Insert( std::move( image ) ) );
  }
  swapchain.currentImage = swapchain.desc.imageCount - 1; // first acquire returns image 0
  return {};
}

std::expected<SwapchainHandle, Error> NullDevice::CreateSwapchain( const SwapchainDesc &desc )
{
  if ( auto valid = Detail::ValidateSwapchainDesc( desc ); !valid )
  {
    Report( MessageSeverity::Error, valid.error() );
    return std::unexpected( Error::InvalidArgument );
  }

  std::scoped_lock lock( m_mutex );
  NullSwapchain swapchain;
  swapchain.desc = desc;
  swapchain.desc.debugName = {};
  swapchain.name = desc.debugName.empty() ? std::string( "Swapchain" ) : std::string( desc.debugName );
  const SwapchainHandle handle = m_swapchains.Insert( std::move( swapchain ) );

  NullSwapchain *stored = m_swapchains.Get( handle );
  if ( auto images = CreateSwapchainImages( handle, *stored ); !images )
    return std::unexpected( images.error() );
  return handle;
}

std::expected<void, Error> NullDevice::ResizeSwapchain( SwapchainHandle handle, Extent2D extent )
{
  std::scoped_lock lock( m_mutex );
  NullSwapchain *swapchain = m_swapchains.Get( handle );
  if ( !swapchain )
  {
    Report( MessageSeverity::Error, "ResizeSwapchain: invalid or destroyed swapchain" );
    return std::unexpected( Error::InvalidHandle );
  }
  if ( m_inFrame && m_frameSwapchain == handle )
  {
    Report( MessageSeverity::Error, "ResizeSwapchain: cannot resize between BeginFrame and EndFrame" );
    return std::unexpected( Error::InvalidUsage );
  }
  if ( extent.width == 0 || extent.height == 0 )
  {
    Report( MessageSeverity::Error, "ResizeSwapchain: extent must be non-zero (skip frames while minimised)" );
    return std::unexpected( Error::InvalidArgument );
  }

  for ( TextureHandle image : swapchain->images )
  {
    if ( std::optional<NullTexture> texture = m_textures.Remove( image ) )
      m_deletionQueue.Push( m_submitted, RetiredResource{ std::move( *texture ) } );
  }
  swapchain->desc.extent = extent;
  return CreateSwapchainImages( handle, *swapchain );
}

std::expected<FrameContext, Error> NullDevice::BeginFrame( SwapchainHandle swapchainHandle )
{
  std::scoped_lock lock( m_mutex );
  if ( m_inFrame )
  {
    Report( MessageSeverity::Error, "BeginFrame: previous frame was not ended with EndFrame" );
    return std::unexpected( Error::InvalidUsage );
  }

  NullSwapchain *swapchain = nullptr;
  if ( swapchainHandle.IsValid() )
  {
    swapchain = m_swapchains.Get( swapchainHandle );
    if ( !swapchain )
    {
      Report( MessageSeverity::Error, "BeginFrame: invalid or destroyed swapchain" );
      return std::unexpected( Error::InvalidHandle );
    }
  }

  const u32 framesInFlight = m_caps.framesInFlight;
  const u32 slot = static_cast<u32>( m_frameNumber % framesInFlight );

  // "Wait" for the GPU to finish the frame that last used this slot.
  m_completed = std::max( m_completed, m_slotRetire[slot] );
  DrainDeletions();

  FrameContext frame;
  frame.frameNumber = m_frameNumber;
  frame.frameSlot = slot;
  frame.status = FrameStatus::Ready;
  if ( swapchain )
  {
    swapchain->currentImage = ( swapchain->currentImage + 1 ) % static_cast<u32>( swapchain->images.size() );
    frame.backbuffer = swapchain->images[swapchain->currentImage];
    frame.extent = swapchain->desc.extent;
  }

  m_inFrame = true;
  m_frameSwapchain = swapchainHandle;
  return frame;
}

std::expected<void, Error> NullDevice::EndFrame( SwapchainHandle swapchainHandle )
{
  std::scoped_lock lock( m_mutex );
  if ( !m_inFrame )
  {
    Report( MessageSeverity::Error, "EndFrame: called without a matching BeginFrame" );
    return std::unexpected( Error::InvalidUsage );
  }
  if ( swapchainHandle != m_frameSwapchain )
  {
    Report( MessageSeverity::Error, "EndFrame: swapchain differs from the one passed to BeginFrame" );
    return std::unexpected( Error::InvalidUsage );
  }

  std::expected<void, Error> result{};
  if ( swapchainHandle.IsValid() )
  {
    const NullSwapchain *swapchain = m_swapchains.Get( swapchainHandle );
    const NullTexture *image = swapchain ? m_textures.Get( swapchain->images[swapchain->currentImage] ) : nullptr;
    if ( !image )
    {
      Report( MessageSeverity::Error, "EndFrame: swapchain was destroyed during the frame" );
      result = std::unexpected( Error::InvalidHandle );
    }
    else if ( image->state != ResourceState::Present )
    {
      Report( MessageSeverity::Error,
              std::format( "EndFrame: backbuffer '{}' is in state {} but must be Present (add a barrier)", image->name,
                           Detail::ToString( image->state ) ) );
      result = std::unexpected( Error::InvalidUsage );
    }
  }

  const u32 slot = static_cast<u32>( m_frameNumber % m_caps.framesInFlight );
  m_slotRetire[slot] = m_submitted;
  ++m_frameNumber;
  m_inFrame = false;
  m_frameSwapchain = {};
  return result;
}

// ---------------------------------------------------------------------------
// Command lists & submission
// ---------------------------------------------------------------------------

CommandList &NullDevice::BeginCommandList( QueueType queue )
{
  std::scoped_lock lock( m_mutex );
  for ( auto &list : m_commandLists )
  {
    if ( !list->IsRecording() )
    {
      list->Reset( queue );
      return *list;
    }
  }
  m_commandLists.push_back( std::make_unique<NullCommandList>( *this, static_cast<u32>( m_commandLists.size() ) ) );
  m_commandLists.back()->Reset( queue );
  return *m_commandLists.back();
}

std::expected<SubmitTicket, Error> NullDevice::Submit( std::span<CommandList *const> lists, const SubmitDesc &desc )
{
  std::scoped_lock lock( m_mutex );

  std::vector<NullCommandList *> nullLists;
  nullLists.reserve( lists.size() );
  bool valid = true;
  for ( CommandList *list : lists )
  {
    auto *nullList = dynamic_cast<NullCommandList *>( list );
    if ( !nullList || &nullList->GetDevice() != this )
    {
      Report( MessageSeverity::Error, "Submit: command list does not belong to this device" );
      return std::unexpected( Error::InvalidArgument );
    }
    if ( !nullList->IsRecording() )
    {
      Report( MessageSeverity::Error, "Submit: command list was already submitted" );
      return std::unexpected( Error::InvalidUsage );
    }
    if ( std::ranges::find( nullLists, nullList ) != nullLists.end() )
    {
      Report( MessageSeverity::Error, "Submit: the same command list appears twice" );
      return std::unexpected( Error::InvalidArgument );
    }
    valid = nullList->ValidateForSubmit() && valid;
    nullLists.push_back( nullList );
  }

  for ( const SubmitTicket &wait : desc.waits )
  {
    if ( wait.value > m_submitted )
    {
      Report( MessageSeverity::Error, "Submit: waits on a ticket that has not been submitted (deadlock)" );
      valid = false;
    }
  }

  if ( !valid )
  {
    for ( NullCommandList *list : nullLists )
      list->MarkSubmitted(); // consumed: a failed submission does not execute
    return std::unexpected( Error::InvalidUsage );
  }

  const u64 ticket = ++m_submitted;
  for ( NullCommandList *list : nullLists )
  {
    for ( const auto &[packed, state] : list->FinalTextureStates() )
    {
      if ( NullTexture *texture = m_textures.Get( TextureHandle::Unpack( packed ) ) )
        texture->state = state;
    }
    for ( const auto &[packed, state] : list->FinalBufferStates() )
    {
      if ( NullBuffer *buffer = m_buffers.Get( BufferHandle::Unpack( packed ) ) )
        buffer->state = state;
    }
    ExecuteTransfers( list->Commands() );
    std::ranges::move( list->Commands(), std::back_inserter( m_submittedCommands ) );
    list->Commands().clear();
    list->MarkSubmitted();
  }
  return SubmitTicket{ QueueType::Graphics, ticket };
}

void NullDevice::ExecuteTransfers( const std::vector<Command> &commands )
{
  for ( const Command &command : commands )
  {
    if ( const auto *copy = std::get_if<Cmd::CopyBuffer>( &command ) )
    {
      const NullBuffer *src = m_buffers.Get( copy->src );
      NullBuffer *dst = m_buffers.Get( copy->dst );
      if ( !src || !dst )
        continue;
      for ( const BufferCopyRegion &region : copy->regions )
      {
        std::memmove( dst->storage.data() + region.dstOffset, src->storage.data() + region.srcOffset,
                      static_cast<std::size_t>( region.size ) );
      }
    }
  }
}

bool NullDevice::IsComplete( SubmitTicket ticket ) const
{
  std::scoped_lock lock( m_mutex );
  return ticket.value <= m_completed;
}

void NullDevice::WaitIdle()
{
  std::scoped_lock lock( m_mutex );
  m_completed = m_submitted;
  DrainDeletions();
}

std::vector<Command> NullDevice::TakeSubmittedCommands()
{
  std::scoped_lock lock( m_mutex );
  return std::exchange( m_submittedCommands, {} );
}

} // namespace XV::RHI::Null
