#include "Validation.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <unordered_set>
#include <utility>

namespace XV::RHI::Detail
{

namespace
{

std::unexpected<std::string> Fail( std::string message )
{
  return std::unexpected<std::string>( std::move( message ) );
}

bool IsVertexFormat( Format format ) noexcept
{
  const FormatInfo info = GetFormatInfo( format );
  return format != Format::Undefined && !info.isCompressed && !info.hasDepth && !info.hasStencil;
}

bool IsValidSampleCount( u32 count ) noexcept
{
  return count == 1 || count == 2 || count == 4 || count == 8;
}

} // namespace

u32 MaxMipLevels( Extent3D extent ) noexcept
{
  const u32 largest = std::max( { extent.width, extent.height, extent.depth, 1u } );
  return static_cast<u32>( std::bit_width( largest ) );
}

ValidationResult ValidateBufferDesc( const BufferDesc &desc, u64 initialDataSize )
{
  if ( desc.size == 0 )
    return Fail( std::format( "Buffer '{}': size must be > 0", desc.debugName ) );
  if ( desc.usage == BufferUsage::None )
    return Fail( std::format( "Buffer '{}': usage must not be None", desc.debugName ) );
  if ( initialDataSize > desc.size )
    return Fail( std::format( "Buffer '{}': initial data ({} B) larger than buffer ({} B)", desc.debugName,
                              initialDataSize, desc.size ) );
  return {};
}

ValidationResult ValidateTextureDesc( const TextureDesc &desc, const DeviceLimits &limits )
{
  const auto name = desc.debugName;
  if ( desc.format == Format::Undefined || desc.format >= Format::Count )
    return Fail( std::format( "Texture '{}': format is undefined", name ) );
  if ( desc.extent.width == 0 || desc.extent.height == 0 || desc.extent.depth == 0 )
    return Fail( std::format( "Texture '{}': extent must be non-zero", name ) );
  if ( desc.usage == TextureUsage::None )
    return Fail( std::format( "Texture '{}': usage must not be None", name ) );
  if ( HasAny( desc.usage, TextureUsage::Present ) )
    return Fail( std::format( "Texture '{}': Present usage is reserved for swapchain images", name ) );
  if ( desc.mipLevels == 0 || desc.mipLevels > MaxMipLevels( desc.extent ) )
    return Fail( std::format( "Texture '{}': mipLevels {} out of range [1, {}]", name, desc.mipLevels,
                              MaxMipLevels( desc.extent ) ) );
  if ( desc.arrayLayers == 0 || desc.arrayLayers > limits.maxTextureArrayLayers )
    return Fail( std::format( "Texture '{}': arrayLayers {} out of range", name, desc.arrayLayers ) );
  if ( !IsValidSampleCount( desc.sampleCount ) )
    return Fail( std::format( "Texture '{}': sampleCount must be 1, 2, 4 or 8", name ) );

  switch ( desc.dimension )
  {
  case TextureDimension::Texture2D:
  case TextureDimension::Texture2DArray:
  case TextureDimension::TextureCube:
    if ( desc.extent.depth != 1 )
      return Fail( std::format( "Texture '{}': 2D textures require depth == 1", name ) );
    if ( desc.extent.width > limits.maxTextureDimension2D || desc.extent.height > limits.maxTextureDimension2D )
      return Fail( std::format( "Texture '{}': exceeds max 2D dimension {}", name, limits.maxTextureDimension2D ) );
    break;
  case TextureDimension::Texture3D:
    if ( desc.arrayLayers != 1 )
      return Fail( std::format( "Texture '{}': 3D textures cannot be arrays", name ) );
    if ( std::max( { desc.extent.width, desc.extent.height, desc.extent.depth } ) > limits.maxTextureDimension3D )
      return Fail( std::format( "Texture '{}': exceeds max 3D dimension {}", name, limits.maxTextureDimension3D ) );
    break;
  }
  if ( desc.dimension == TextureDimension::Texture2D && desc.arrayLayers != 1 )
    return Fail( std::format( "Texture '{}': use Texture2DArray for arrayLayers > 1", name ) );
  if ( desc.dimension == TextureDimension::TextureCube &&
       ( desc.arrayLayers % 6 != 0 || desc.extent.width != desc.extent.height ) )
    return Fail( std::format( "Texture '{}': cube textures need square faces and arrayLayers % 6 == 0", name ) );

  const FormatInfo info = GetFormatInfo( desc.format );
  const bool depthStencil = info.hasDepth || info.hasStencil;
  if ( HasAny( desc.usage, TextureUsage::DepthStencil ) && !depthStencil )
    return Fail( std::format( "Texture '{}': DepthStencil usage requires a depth/stencil format", name ) );
  if ( HasAny( desc.usage, TextureUsage::RenderTarget ) && ( depthStencil || info.isCompressed ) )
    return Fail( std::format( "Texture '{}': RenderTarget usage requires a colour format", name ) );
  if ( HasAny( desc.usage, TextureUsage::Storage ) && ( depthStencil || info.isCompressed || info.isSrgb ) )
    return Fail( std::format( "Texture '{}': Storage usage requires a linear, uncompressed colour format", name ) );
  if ( desc.sampleCount > 1 && ( desc.mipLevels != 1 || desc.dimension == TextureDimension::Texture3D ||
                                 HasAny( desc.usage, TextureUsage::Storage ) ) )
    return Fail( std::format( "Texture '{}': multisampled textures must be single-mip 2D, non-storage", name ) );
  if ( info.isCompressed && ( desc.extent.width % info.blockWidth != 0 || desc.extent.height % info.blockHeight != 0 ) )
    return Fail( std::format( "Texture '{}': compressed extent must be a multiple of the block size", name ) );
  return {};
}

ValidationResult ValidateSamplerDesc( const SamplerDesc &desc )
{
  if ( desc.maxAnisotropy < 1.0f || desc.maxAnisotropy > 16.0f )
    return Fail( std::format( "Sampler '{}': maxAnisotropy must be in [1, 16]", desc.debugName ) );
  if ( desc.minLod > desc.maxLod )
    return Fail( std::format( "Sampler '{}': minLod > maxLod", desc.debugName ) );
  return {};
}

ValidationResult ValidateShaderDesc( const ShaderDesc &desc )
{
  if ( std::popcount( std::to_underlying( desc.stage ) ) != 1 )
    return Fail( std::format( "Shader '{}': stage must be exactly one of Vertex, Fragment, Compute", desc.debugName ) );
  if ( desc.code.empty() )
    return Fail( std::format( "Shader '{}': empty bytecode", desc.debugName ) );
  if ( desc.entryPoint.empty() )
    return Fail( std::format( "Shader '{}': empty entry point", desc.debugName ) );
  return {};
}

ValidationResult ValidateBindGroupLayoutDesc( const BindGroupLayoutDesc &desc )
{
  std::unordered_set<u32> seen;
  for ( const BindGroupLayoutEntry &entry : desc.entries )
  {
    if ( !seen.insert( entry.binding ).second )
      return Fail( std::format( "BindGroupLayout '{}': duplicate binding {}", desc.debugName, entry.binding ) );
    if ( entry.count == 0 )
      return Fail( std::format( "BindGroupLayout '{}': binding {} has count 0", desc.debugName, entry.binding ) );
    if ( entry.visibility == ShaderStage::None )
      return Fail( std::format( "BindGroupLayout '{}': binding {} has no visibility", desc.debugName, entry.binding ) );
  }
  return {};
}

ValidationResult ValidateSwapchainDesc( const SwapchainDesc &desc )
{
  if ( desc.extent.width == 0 || desc.extent.height == 0 )
    return Fail( std::format( "Swapchain '{}': extent must be non-zero", desc.debugName ) );
  if ( desc.imageCount < 2 || desc.imageCount > 4 )
    return Fail( std::format( "Swapchain '{}': imageCount must be in [2, 4]", desc.debugName ) );
  const FormatInfo info = GetFormatInfo( desc.format );
  if ( desc.format == Format::Undefined || info.hasDepth || info.isCompressed )
    return Fail( std::format( "Swapchain '{}': format must be a colour format", desc.debugName ) );
  return {};
}

ValidationResult ValidateGraphicsPipelineDesc( const GraphicsPipelineDesc &desc, const DeviceLimits &limits )
{
  const auto name = desc.debugName;
  if ( !desc.vertexShader.IsValid() )
    return Fail( std::format( "Pipeline '{}': vertex shader is required", name ) );
  if ( desc.bindGroupLayouts.size() > limits.maxBindGroups )
    return Fail( std::format( "Pipeline '{}': {} bind groups exceeds budget of {}", name, desc.bindGroupLayouts.size(),
                              limits.maxBindGroups ) );
  if ( desc.pushConstantSize > limits.maxPushConstantSize )
    return Fail( std::format( "Pipeline '{}': push constants {} B exceed {} B", name, desc.pushConstantSize,
                              limits.maxPushConstantSize ) );
  if ( desc.pushConstantSize % 4 != 0 )
    return Fail( std::format( "Pipeline '{}': push constant size must be a multiple of 4", name ) );
  if ( desc.colorTargets.size() > limits.maxColorAttachments )
    return Fail( std::format( "Pipeline '{}': {} colour targets exceeds {}", name, desc.colorTargets.size(),
                              limits.maxColorAttachments ) );
  if ( desc.colorTargets.empty() && desc.depthStencilFormat == Format::Undefined )
    return Fail( std::format( "Pipeline '{}': needs at least one colour target or a depth format", name ) );
  if ( desc.vertexBuffers.size() > limits.maxVertexBuffers )
    return Fail( std::format( "Pipeline '{}': too many vertex buffers", name ) );
  if ( desc.vertexAttributes.size() > limits.maxVertexAttributes )
    return Fail( std::format( "Pipeline '{}': too many vertex attributes", name ) );
  if ( !IsValidSampleCount( desc.sampleCount ) )
    return Fail( std::format( "Pipeline '{}': sampleCount must be 1, 2, 4 or 8", name ) );

  for ( const ColorTargetState &target : desc.colorTargets )
  {
    const FormatInfo info = GetFormatInfo( target.format );
    if ( target.format == Format::Undefined || info.hasDepth || info.isCompressed )
      return Fail( std::format( "Pipeline '{}': colour target format must be a renderable colour format", name ) );
  }
  if ( desc.depthStencilFormat != Format::Undefined && !IsDepthStencilFormat( desc.depthStencilFormat ) )
    return Fail( std::format( "Pipeline '{}': depthStencilFormat is not a depth format", name ) );
  if ( ( desc.depthStencil.depthTestEnable || desc.depthStencil.depthWriteEnable ) &&
       desc.depthStencilFormat == Format::Undefined )
    return Fail( std::format( "Pipeline '{}': depth test/write enabled without a depth format", name ) );

  std::unordered_set<u32> bindings;
  for ( const VertexBufferLayout &layout : desc.vertexBuffers )
  {
    if ( layout.binding >= limits.maxVertexBuffers || !bindings.insert( layout.binding ).second )
      return Fail(
          std::format( "Pipeline '{}': invalid or duplicate vertex buffer binding {}", name, layout.binding ) );
  }
  std::unordered_set<u32> locations;
  for ( const VertexAttribute &attribute : desc.vertexAttributes )
  {
    if ( !bindings.contains( attribute.binding ) )
      return Fail( std::format( "Pipeline '{}': attribute {} references unknown binding {}", name, attribute.location,
                                attribute.binding ) );
    if ( !locations.insert( attribute.location ).second )
      return Fail( std::format( "Pipeline '{}': duplicate attribute location {}", name, attribute.location ) );
    if ( !IsVertexFormat( attribute.format ) )
      return Fail( std::format( "Pipeline '{}': attribute {} has a non-vertex format", name, attribute.location ) );
  }
  return {};
}

ValidationResult ValidateBindingBudget( std::span<const std::span<const BindGroupLayoutEntry>> sets,
                                        u32 pushConstantSize, const DeviceLimits &limits )
{
  if ( sets.size() > limits.maxBindGroups )
    return Fail( std::format( "{} bind groups exceeds budget of {}", sets.size(), limits.maxBindGroups ) );
  if ( pushConstantSize > limits.maxPushConstantSize )
    return Fail( std::format( "push constants {} B exceed {} B", pushConstantSize, limits.maxPushConstantSize ) );

  struct StageBudget
  {
    ShaderStage stage;
    std::string_view name;
    u32 samplers = 0, textures = 0, storageBuffers = 0, storageTextures = 0, uniformBuffers = 0;
  };
  std::array<StageBudget, 3> stages{
    { { ShaderStage::Vertex, "vertex" }, { ShaderStage::Fragment, "fragment" }, { ShaderStage::Compute, "compute" } }
  };

  for ( const auto &entries : sets )
  {
    for ( const BindGroupLayoutEntry &entry : entries )
    {
      for ( StageBudget &stage : stages )
      {
        if ( !HasAny( entry.visibility, stage.stage ) )
          continue;
        switch ( entry.type )
        {
        case BindingType::Sampler: stage.samplers += entry.count; break;
        case BindingType::SampledTexture: stage.textures += entry.count; break;
        case BindingType::StorageTexture: stage.storageTextures += entry.count; break;
        case BindingType::StorageBuffer:
        case BindingType::ReadOnlyStorageBuffer: stage.storageBuffers += entry.count; break;
        case BindingType::UniformBuffer:
        case BindingType::DynamicUniformBuffer: stage.uniformBuffers += entry.count; break;
        }
      }
    }
  }

  for ( const StageBudget &stage : stages )
  {
    const auto check = [&]( u32 used, u32 budget, std::string_view what ) -> ValidationResult
    {
      if ( used > budget )
        return Fail( std::format( "{} stage uses {} {} (budget {})", stage.name, used, what, budget ) );
      return {};
    };
    if ( auto r = check( stage.samplers, limits.maxSamplersPerStage, "samplers" ); !r )
      return r;
    if ( auto r = check( stage.textures, limits.maxSampledTexturesPerStage, "sampled textures" ); !r )
      return r;
    if ( auto r = check( stage.storageBuffers, limits.maxStorageBuffersPerStage, "storage buffers" ); !r )
      return r;
    if ( auto r = check( stage.storageTextures, limits.maxStorageTexturesPerStage, "storage textures" ); !r )
      return r;
    if ( auto r = check( stage.uniformBuffers, limits.maxUniformBuffersPerStage, "uniform buffers" ); !r )
      return r;
  }
  return {};
}

bool IsStateAllowed( ResourceState state, BufferUsage usage ) noexcept
{
  struct Rule
  {
    ResourceState state;
    BufferUsage requires_;
  };
  static constexpr std::array rules{
    Rule{ ResourceState::VertexBuffer, BufferUsage::Vertex },
    Rule{ ResourceState::IndexBuffer, BufferUsage::Index },
    Rule{ ResourceState::UniformBuffer, BufferUsage::Uniform },
    Rule{ ResourceState::IndirectArgument, BufferUsage::Indirect },
    Rule{ ResourceState::ShaderResource, BufferUsage::Storage | BufferUsage::Uniform },
    Rule{ ResourceState::UnorderedAccess, BufferUsage::Storage },
    Rule{ ResourceState::CopySrc, BufferUsage::CopySrc },
    Rule{ ResourceState::CopyDst, BufferUsage::CopyDst },
  };
  constexpr ResourceState textureOnly = ResourceState::RenderTarget | ResourceState::DepthWrite |
                                        ResourceState::DepthRead | ResourceState::Present | ResourceState::ResolveSrc |
                                        ResourceState::ResolveDst;
  if ( HasAny( state, textureOnly ) )
    return false;
  for ( const Rule &rule : rules )
  {
    if ( HasAny( state, rule.state ) && !HasAny( usage, rule.requires_ ) )
      return false;
  }
  return true;
}

bool IsStateAllowed( ResourceState state, TextureUsage usage ) noexcept
{
  struct Rule
  {
    ResourceState state;
    TextureUsage requires_;
  };
  static constexpr std::array rules{
    Rule{ ResourceState::ShaderResource, TextureUsage::Sampled | TextureUsage::Storage },
    Rule{ ResourceState::UnorderedAccess, TextureUsage::Storage },
    Rule{ ResourceState::RenderTarget, TextureUsage::RenderTarget },
    Rule{ ResourceState::DepthWrite, TextureUsage::DepthStencil },
    Rule{ ResourceState::DepthRead, TextureUsage::DepthStencil },
    Rule{ ResourceState::CopySrc, TextureUsage::CopySrc },
    Rule{ ResourceState::CopyDst, TextureUsage::CopyDst },
    Rule{ ResourceState::Present, TextureUsage::Present },
    Rule{ ResourceState::ResolveSrc, TextureUsage::RenderTarget },
    Rule{ ResourceState::ResolveDst, TextureUsage::RenderTarget },
  };
  constexpr ResourceState bufferOnly = ResourceState::VertexBuffer | ResourceState::IndexBuffer |
                                       ResourceState::UniformBuffer | ResourceState::IndirectArgument;
  if ( HasAny( state, bufferOnly ) )
    return false;
  for ( const Rule &rule : rules )
  {
    if ( HasAny( state, rule.state ) && !HasAny( usage, rule.requires_ ) )
      return false;
  }
  return true;
}

u64 BufferTextureCopySpan( Format format, const BufferTextureCopyRegion &region ) noexcept
{
  const FormatInfo info = GetFormatInfo( format );
  const u64 rowTexels = region.bufferRowLength != 0 ? region.bufferRowLength : region.extent.width;
  const u64 blocksPerRow = ( rowTexels + info.blockWidth - 1 ) / info.blockWidth;
  const u64 rows = ( static_cast<u64>( region.extent.height ) + info.blockHeight - 1 ) / info.blockHeight;
  const u64 slices = static_cast<u64>( region.extent.depth ) * region.layerCount;
  return blocksPerRow * info.bytesPerBlock * rows * slices;
}

ValidationResult ValidateBufferTextureCopy( const BufferDesc &buffer, const TextureDesc &texture,
                                            const BufferTextureCopyRegion &region )
{
  if ( region.mipLevel >= texture.mipLevels || region.layerCount == 0 ||
       region.baseArrayLayer + region.layerCount > texture.arrayLayers )
    return std::unexpected( std::string( "copy region mip/layer out of range" ) );
  const u32 mipWidth = std::max( 1u, texture.extent.width >> region.mipLevel );
  const u32 mipHeight = std::max( 1u, texture.extent.height >> region.mipLevel );
  const u32 mipDepth = std::max( 1u, texture.extent.depth >> region.mipLevel );
  if ( region.extent.width == 0 || region.extent.height == 0 || region.extent.depth == 0 ||
       region.extent.width > mipWidth || region.extent.height > mipHeight || region.extent.depth > mipDepth )
    return std::unexpected( std::format( "copy extent {}x{}x{} exceeds mip {} ({}x{}x{})", region.extent.width,
                                         region.extent.height, region.extent.depth, region.mipLevel, mipWidth,
                                         mipHeight, mipDepth ) );
  if ( region.bufferRowLength != 0 && region.bufferRowLength < region.extent.width )
    return std::unexpected( std::string( "bufferRowLength is smaller than the copy width" ) );
  const FormatInfo info = GetFormatInfo( texture.format );
  if ( info.hasDepth && info.hasStencil )
    return std::unexpected( std::string( "buffer copies of combined depth/stencil formats are not portable" ) );
  if ( region.bufferOffset % info.bytesPerBlock != 0 )
    return std::unexpected(
        std::format( "bufferOffset must be a multiple of the texel block size ({})", info.bytesPerBlock ) );
  const u64 span = BufferTextureCopySpan( texture.format, region );
  if ( region.bufferOffset > buffer.size || span > buffer.size - region.bufferOffset )
    return std::unexpected( std::format( "copy needs {} bytes at offset {} but the buffer holds {}", span,
                                         region.bufferOffset, buffer.size ) );
  return {};
}

bool IsValidStateCombination( ResourceState state ) noexcept
{
  constexpr ResourceState writeStates = ResourceState::Common | ResourceState::UnorderedAccess |
                                        ResourceState::RenderTarget | ResourceState::DepthWrite |
                                        ResourceState::CopyDst | ResourceState::ResolveDst | ResourceState::Present;
  if ( !HasAny( state, writeStates ) )
    return true;
  const auto bits = std::to_underlying( state );
  return ( bits & ( bits - 1 ) ) == 0; // exactly one bit set
}

std::string ToString( ResourceState state )
{
  if ( state == ResourceState::Undefined )
    return "Undefined";
  static constexpr std::array<std::pair<ResourceState, std::string_view>, 15> names{ {
      { ResourceState::Common, "Common" },
      { ResourceState::VertexBuffer, "VertexBuffer" },
      { ResourceState::IndexBuffer, "IndexBuffer" },
      { ResourceState::UniformBuffer, "UniformBuffer" },
      { ResourceState::IndirectArgument, "IndirectArgument" },
      { ResourceState::ShaderResource, "ShaderResource" },
      { ResourceState::UnorderedAccess, "UnorderedAccess" },
      { ResourceState::RenderTarget, "RenderTarget" },
      { ResourceState::DepthWrite, "DepthWrite" },
      { ResourceState::DepthRead, "DepthRead" },
      { ResourceState::CopySrc, "CopySrc" },
      { ResourceState::CopyDst, "CopyDst" },
      { ResourceState::Present, "Present" },
      { ResourceState::ResolveSrc, "ResolveSrc" },
      { ResourceState::ResolveDst, "ResolveDst" },
  } };
  std::string out;
  for ( const auto &[flag, name] : names )
  {
    if ( HasAny( state, flag ) )
    {
      if ( !out.empty() )
        out += '|';
      out += name;
    }
  }
  return out;
}

} // namespace XV::RHI::Detail
