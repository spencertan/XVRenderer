#pragma once

#include <xv/rhi/CommandList.hpp>

#include <string>
#include <variant>
#include <vector>

namespace XV::RHI::Null
{

// Recorded commands of the Null backend. Tests inspect these to verify what a
// renderer recorded, without a GPU.
namespace Cmd
{
struct Barrier
{
  std::vector<BufferBarrier> buffers;
  std::vector<TextureBarrier> textures;
};
struct BeginRenderPass
{
  std::vector<TextureHandle> colorAttachments;
  TextureHandle depthAttachment;
  Extent2D extent;
  std::string name;
};
struct EndRenderPass
{
};
struct SetPipeline
{
  PipelineHandle pipeline;
};
struct SetBindGroup
{
  u32 set = 0;
  BindGroupHandle group;
  std::vector<u32> dynamicOffsets;
};
struct PushConstants
{
  u32 offset = 0;
  std::vector<std::byte> data;
};
struct SetViewport
{
  Viewport viewport;
};
struct SetScissor
{
  Rect2D scissor;
};
struct SetVertexBuffers
{
  u32 firstBinding = 0;
  std::vector<BufferBinding> buffers;
};
struct SetIndexBuffer
{
  BufferBinding buffer;
  IndexType type = IndexType::UInt32;
};
struct Draw
{
  DrawArgs args;
};
struct DrawIndexed
{
  DrawIndexedArgs args;
};
struct Dispatch
{
  u32 x = 0, y = 0, z = 0;
};
struct CopyBuffer
{
  BufferHandle src, dst;
  std::vector<BufferCopyRegion> regions;
};
struct CopyBufferToTexture
{
  BufferHandle src;
  TextureHandle dst;
  std::vector<BufferTextureCopyRegion> regions;
};
struct CopyTextureToBuffer
{
  TextureHandle src;
  BufferHandle dst;
  std::vector<BufferTextureCopyRegion> regions;
};
struct BeginDebugLabel
{
  std::string name;
};
struct EndDebugLabel
{
};
} // namespace Cmd

using Command =
    std::variant<Cmd::Barrier, Cmd::BeginRenderPass, Cmd::EndRenderPass, Cmd::SetPipeline, Cmd::SetBindGroup,
                 Cmd::PushConstants, Cmd::SetViewport, Cmd::SetScissor, Cmd::SetVertexBuffers, Cmd::SetIndexBuffer,
                 Cmd::Draw, Cmd::DrawIndexed, Cmd::Dispatch, Cmd::CopyBuffer, Cmd::CopyBufferToTexture,
                 Cmd::CopyTextureToBuffer, Cmd::BeginDebugLabel, Cmd::EndDebugLabel>;

} // namespace XV::RHI::Null
