#pragma once

#include "VkCommon.hpp"

#include <xv/rhi/Types.hpp>

#include <optional>

namespace XV::RHI::Vulkan
{

enum class ResourceKind : u8
{
  Buffer,
  Texture,
};

// One side of a synchronization2 barrier.
struct SyncScope
{
  VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
  VkAccessFlags2 access = VK_ACCESS_2_NONE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; // textures only
};

// ResourceState -> sync2 mapping table (playbook M2, research §2.4).
//
//  * Read-only states may be OR-ed together; the scope is the union of their
//    stages and accesses. A texture in more than one read state uses
//    READ_ONLY_OPTIMAL when every state allows it, else GENERAL.
//  * Write states (Common, UnorderedAccess, RenderTarget, DepthWrite, CopyDst,
//    ResolveDst, Present) must appear alone.
//  * Undefined is only a source ("discard contents"). Undefined and Present as
//    a source wait on ALL_COMMANDS with no access, which chains with the
//    swapchain-acquire semaphore wait and orders the layout transition after
//    any earlier reads (write-after-read needs only an execution dependency).
//  * Present as a destination is ALL_COMMANDS / no access; the frame's present
//    semaphore is signalled at ALL_COMMANDS so it covers the transition.
//
// Returns nullopt for combinations that are invalid for the resource kind.
[[nodiscard]] std::optional<SyncScope> GetSourceScope( ResourceState before, ResourceKind kind ) noexcept;
[[nodiscard]] std::optional<SyncScope> GetDestinationScope( ResourceState after, ResourceKind kind ) noexcept;

// Stage mask at which a submission waits on a swapchain-acquire semaphore.
// It covers every stage that can first touch a backbuffer (attachment output,
// transfers, and barriers whose source is ALL_COMMANDS).
inline constexpr VkPipelineStageFlags2 AcquireWaitStages =
    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;

} // namespace XV::RHI::Vulkan
