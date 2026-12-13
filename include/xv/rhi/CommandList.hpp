#pragma once

#include <xv/rhi/Desc.hpp>

#include <span>
#include <string_view>

namespace XV::RHI
{

struct BufferBarrier
{
  BufferHandle buffer{};
  ResourceState before = ResourceState::Undefined;
  ResourceState after = ResourceState::Undefined;
};

struct TextureBarrier
{
  TextureHandle texture{};
  ResourceState before = ResourceState::Undefined; // Undefined = discard contents
  ResourceState after = ResourceState::Undefined;
  SubresourceRange range = SubresourceRange::All();
};

struct BufferBinding
{
  BufferHandle buffer{};
  u64 offset = 0;
};

enum class IndexType : u8
{
  UInt16,
  UInt32,
};

struct DrawArgs
{
  u32 vertexCount = 0;
  u32 instanceCount = 1;
  u32 firstVertex = 0;
  u32 firstInstance = 0;
};

struct DrawIndexedArgs
{
  u32 indexCount = 0;
  u32 instanceCount = 1;
  u32 firstIndex = 0;
  i32 vertexOffset = 0;
  u32 firstInstance = 0;
};

struct BufferCopyRegion
{
  u64 srcOffset = 0;
  u64 dstOffset = 0;
  u64 size = 0;
};

struct BufferTextureCopyRegion
{
  u64 bufferOffset = 0;
  u32 bufferRowLength = 0; // in texels; 0 = tightly packed
  u32 mipLevel = 0;
  u32 baseArrayLayer = 0;
  u32 layerCount = 1;
  Extent3D extent{};
};

// Command recording interface (ADR-001).
//
// Rules shared by every backend (validated by the Null backend and in debug
// builds of the others):
//  * Draws are only legal inside BeginRenderPass/EndRenderPass.
//  * Barriers, copies and dispatches are only legal outside render passes.
//  * Graphics state (pipeline, bind groups, vertex/index buffers) is scoped to
//    a render pass: BeginRenderPass resets it (Metal encoder semantics), and
//    sets viewport and scissor to the full render area.
//  * The bound pipeline's attachment formats must match the current pass.
//  * Every bind group the pipeline declares must be bound before a draw.
//  * Push constants are at most Limits::MaxPushConstantSize bytes.
//  * Debug labels must be balanced before Submit.
//
// A command list is obtained from Device::BeginCommandList, recorded on one
// thread, and handed back with Device::Submit. Recording never fails at the
// call site: violations are reported through the device's message callback
// and make the subsequent Submit return Error::InvalidUsage.
class CommandList
{
public:
  CommandList( const CommandList & ) = delete;
  CommandList &operator=( const CommandList & ) = delete;
  CommandList( CommandList && ) = delete;
  CommandList &operator=( CommandList && ) = delete;

  [[nodiscard]] virtual QueueType GetQueueType() const noexcept = 0;

  // Synchronisation
  virtual void Barrier( std::span<const BufferBarrier> buffers, std::span<const TextureBarrier> textures ) = 0;
  void Barrier( const TextureBarrier &texture ) { Barrier( {}, std::span{ &texture, 1 } ); }
  void Barrier( const BufferBarrier &buffer ) { Barrier( std::span{ &buffer, 1 }, {} ); }

  // Render passes
  virtual void BeginRenderPass( const RenderPassDesc &desc ) = 0;
  virtual void EndRenderPass() = 0;

  // State
  virtual void SetPipeline( PipelineHandle pipeline ) = 0;
  virtual void SetBindGroup( u32 set, BindGroupHandle group, std::span<const u32> dynamicOffsets = {} ) = 0;
  virtual void PushConstants( std::span<const std::byte> data, u32 offset = 0 ) = 0;
  virtual void SetViewport( const Viewport &viewport ) = 0;
  virtual void SetScissor( const Rect2D &scissor ) = 0;
  virtual void SetVertexBuffers( u32 firstBinding, std::span<const BufferBinding> buffers ) = 0;
  virtual void SetIndexBuffer( BufferBinding buffer, IndexType type ) = 0;

  // Work
  virtual void Draw( const DrawArgs &args ) = 0;
  virtual void DrawIndexed( const DrawIndexedArgs &args ) = 0;
  virtual void Dispatch( u32 groupsX, u32 groupsY, u32 groupsZ ) = 0;

  // Transfers
  virtual void CopyBuffer( BufferHandle src, BufferHandle dst, std::span<const BufferCopyRegion> regions ) = 0;
  virtual void CopyBufferToTexture( BufferHandle src, TextureHandle dst,
                                    std::span<const BufferTextureCopyRegion> regions ) = 0;
  // Texture readback (e.g. into a Readback buffer). `src` must be in CopySrc.
  // Copies into host-visible buffers are visible through MapBuffer once the
  // submission's ticket is complete (no barrier to a "host" state is needed).
  virtual void CopyTextureToBuffer( TextureHandle src, BufferHandle dst,
                                    std::span<const BufferTextureCopyRegion> regions ) = 0;

  // Debug markers (RenderDoc / Nsight / Xcode)
  virtual void BeginDebugLabel( std::string_view name, const ClearColor &color = { 1.0f, 1.0f, 1.0f, 1.0f } ) = 0;
  virtual void EndDebugLabel() = 0;

protected:
  CommandList() = default;
  ~CommandList() = default; // owned by the Device
};

// RAII helpers ---------------------------------------------------------------

class [[nodiscard]] ScopedRenderPass
{
  CommandList &m_cmd;

public:
  ScopedRenderPass( CommandList &cmd, const RenderPassDesc &desc ) : m_cmd( cmd ) { m_cmd.BeginRenderPass( desc ); }
  ~ScopedRenderPass() { m_cmd.EndRenderPass(); }
  ScopedRenderPass( const ScopedRenderPass & ) = delete;
  ScopedRenderPass &operator=( const ScopedRenderPass & ) = delete;
  ScopedRenderPass( ScopedRenderPass && ) = delete;
  ScopedRenderPass &operator=( ScopedRenderPass && ) = delete;
};

class [[nodiscard]] ScopedDebugLabel
{
  CommandList &m_cmd;

public:
  ScopedDebugLabel( CommandList &cmd, std::string_view name, const ClearColor &color = { 1.0f, 1.0f, 1.0f, 1.0f } )
    : m_cmd( cmd )
  {
    m_cmd.BeginDebugLabel( name, color );
  }
  ~ScopedDebugLabel() { m_cmd.EndDebugLabel(); }
  ScopedDebugLabel( const ScopedDebugLabel & ) = delete;
  ScopedDebugLabel &operator=( const ScopedDebugLabel & ) = delete;
  ScopedDebugLabel( ScopedDebugLabel && ) = delete;
  ScopedDebugLabel &operator=( ScopedDebugLabel && ) = delete;
};

} // namespace XV::RHI
