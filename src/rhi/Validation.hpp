#pragma once

#include <xv/rhi/Capabilities.hpp>
#include <xv/rhi/CommandList.hpp>
#include <xv/rhi/Desc.hpp>

#include <expected>
#include <span>
#include <string>

namespace XV::RHI::Detail
{

// Backend-independent descriptor validation. Every backend runs these before
// touching its native API, so all backends reject the same inputs.
using ValidationResult = std::expected<void, std::string>;

[[nodiscard]] u32 MaxMipLevels( Extent3D extent ) noexcept;

// Bytes of buffer memory a buffer<->texture copy region spans, starting at
// region.bufferOffset (block-compressed formats are measured in blocks).
[[nodiscard]] u64 BufferTextureCopySpan( Format format, const BufferTextureCopyRegion &region ) noexcept;

// Checks a buffer<->texture copy region against both resources.
[[nodiscard]] ValidationResult ValidateBufferTextureCopy( const BufferDesc &buffer, const TextureDesc &texture,
                                                          const BufferTextureCopyRegion &region );

[[nodiscard]] ValidationResult ValidateBufferDesc( const BufferDesc &desc, u64 initialDataSize );
[[nodiscard]] ValidationResult ValidateTextureDesc( const TextureDesc &desc, const DeviceLimits &limits );
[[nodiscard]] ValidationResult ValidateSamplerDesc( const SamplerDesc &desc );
[[nodiscard]] ValidationResult ValidateShaderDesc( const ShaderDesc &desc );
[[nodiscard]] ValidationResult ValidateBindGroupLayoutDesc( const BindGroupLayoutDesc &desc );
[[nodiscard]] ValidationResult ValidateSwapchainDesc( const SwapchainDesc &desc );

// Structural checks that do not need to resolve handles.
[[nodiscard]] ValidationResult ValidateGraphicsPipelineDesc( const GraphicsPipelineDesc &desc,
                                                             const DeviceLimits &limits );

// Per-stage binding budget across all bind groups of a pipeline (ADR-003).
// `sets[i]` holds the entries of the layout bound at set i.
[[nodiscard]] ValidationResult ValidateBindingBudget( std::span<const std::span<const BindGroupLayoutEntry>> sets,
                                                      u32 pushConstantSize, const DeviceLimits &limits );

// Which resource states a resource may be transitioned into, given its usage.
[[nodiscard]] bool IsStateAllowed( ResourceState state, BufferUsage usage ) noexcept;
[[nodiscard]] bool IsStateAllowed( ResourceState state, TextureUsage usage ) noexcept;

// Write states (Common, UnorderedAccess, RenderTarget, DepthWrite, CopyDst,
// ResolveDst, Present) are exclusive; read states may be combined.
// Undefined is valid here (callers decide where it may appear).
[[nodiscard]] bool IsValidStateCombination( ResourceState state ) noexcept;

[[nodiscard]] std::string ToString( ResourceState state );

} // namespace XV::RHI::Detail
