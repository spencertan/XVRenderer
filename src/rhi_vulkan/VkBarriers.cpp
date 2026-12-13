#include "VkBarriers.hpp"

#include "rhi/Validation.hpp"

#include <array>
#include <bit>

namespace XV::RHI::Vulkan
{

namespace
{

constexpr VkPipelineStageFlags2 ShaderStages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkPipelineStageFlags2 FragmentTests =
    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr VkPipelineStageFlags2 TransferStages = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;

struct StateEntry
{
  ResourceState state;
  bool buffer;  // legal on buffers
  bool texture; // legal on textures
  VkPipelineStageFlags2 stages;
  VkAccessFlags2 bufferAccess;
  VkAccessFlags2 textureAccess;
  VkImageLayout layout;
  bool readOnlyOptimal; // may share READ_ONLY_OPTIMAL with other read states
};

// clang-format off
constexpr std::array<StateEntry, 14> StateTable{ {
  { ResourceState::Common, true, true, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
    VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, false },
  { ResourceState::VertexBuffer, true, false, VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
    VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED, false },
  { ResourceState::IndexBuffer, true, false, VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT,
    VK_ACCESS_2_INDEX_READ_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED, false },
  { ResourceState::UniformBuffer, true, false, ShaderStages,
    VK_ACCESS_2_UNIFORM_READ_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED, false },
  { ResourceState::IndirectArgument, true, false, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
    VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED, false },
  { ResourceState::ShaderResource, true, true, ShaderStages,
    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT,
    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, true },
  { ResourceState::UnorderedAccess, true, true, ShaderStages,
    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, false },
  { ResourceState::RenderTarget, false, true, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
    VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, false },
  { ResourceState::DepthWrite, false, true, FragmentTests, VK_ACCESS_2_NONE,
    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, false },
  { ResourceState::DepthRead, false, true, FragmentTests, VK_ACCESS_2_NONE,
    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, true },
  { ResourceState::CopySrc, true, true, TransferStages, VK_ACCESS_2_TRANSFER_READ_BIT,
    VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, false },
  { ResourceState::CopyDst, true, true, TransferStages, VK_ACCESS_2_TRANSFER_WRITE_BIT,
    VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, false },
  // Resolves happen inside dynamic-rendering passes (ADR-001): attachment scopes.
  { ResourceState::ResolveSrc, false, true, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, false },
  { ResourceState::ResolveDst, false, true, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, false },
} };
// clang-format on

std::optional<SyncScope> Combine( ResourceState state, ResourceKind kind ) noexcept
{
  if ( !Detail::IsValidStateCombination( state ) )
    return std::nullopt;

  SyncScope scope;
  u32 matched = 0;
  bool allReadOnlyOptimal = true;
  for ( const StateEntry &entry : StateTable )
  {
    if ( !HasAny( state, entry.state ) )
      continue;
    const bool legal = kind == ResourceKind::Buffer ? entry.buffer : entry.texture;
    if ( !legal )
      return std::nullopt;
    ++matched;
    scope.stages |= entry.stages;
    scope.access |= kind == ResourceKind::Buffer ? entry.bufferAccess : entry.textureAccess;
    scope.layout = entry.layout;
    allReadOnlyOptimal = allReadOnlyOptimal && entry.readOnlyOptimal;
  }
  // Every bit of `state` must have been recognised (Present is handled by the callers).
  if ( std::popcount( std::to_underlying( state ) ) != static_cast<int>( matched ) )
    return std::nullopt;

  if ( kind == ResourceKind::Buffer )
    scope.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  else if ( matched > 1 )
    scope.layout = allReadOnlyOptimal ? VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
  return scope;
}

} // namespace

std::optional<SyncScope> GetSourceScope( ResourceState before, ResourceKind kind ) noexcept
{
  if ( before == ResourceState::Undefined )
    return SyncScope{ VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED };
  if ( before == ResourceState::Present )
  {
    if ( kind != ResourceKind::Texture )
      return std::nullopt;
    return SyncScope{ VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR };
  }
  return Combine( before, kind );
}

std::optional<SyncScope> GetDestinationScope( ResourceState after, ResourceKind kind ) noexcept
{
  if ( after == ResourceState::Undefined )
    return std::nullopt;
  if ( after == ResourceState::Present )
  {
    if ( kind != ResourceKind::Texture )
      return std::nullopt;
    return SyncScope{ VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR };
  }
  return Combine( after, kind );
}

} // namespace XV::RHI::Vulkan
