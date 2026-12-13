// ResourceState -> synchronization2 mapping table (playbook M2 exit criterion).
// Pure functions: no Vulkan driver is needed.
#include "rhi/Validation.hpp"
#include "rhi_vulkan/VkBarriers.hpp"
#include "rhi_vulkan/VkFormats.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <optional>
#include <utility>
#include <vector>

using namespace XV;
using namespace XV::RHI;
using namespace XV::RHI::Vulkan;

namespace
{

constexpr std::array AllStates{
  ResourceState::Common,          ResourceState::VertexBuffer,     ResourceState::IndexBuffer,
  ResourceState::UniformBuffer,   ResourceState::IndirectArgument, ResourceState::ShaderResource,
  ResourceState::UnorderedAccess, ResourceState::RenderTarget,     ResourceState::DepthWrite,
  ResourceState::DepthRead,       ResourceState::CopySrc,          ResourceState::CopyDst,
  ResourceState::Present,         ResourceState::ResolveSrc,       ResourceState::ResolveDst,
};

constexpr VkPipelineStageFlags2 ShaderStages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkPipelineStageFlags2 TransferStages = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT |
                                                 VK_PIPELINE_STAGE_2_BLIT_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT |
                                                 VK_PIPELINE_STAGE_2_CLEAR_BIT;

// Vulkan spec, "Supported access types": every access bit must be supported
// by at least one stage of the same scope (ALL_COMMANDS supports all).
bool AccessSupportedByStages( VkAccessFlags2 access, VkPipelineStageFlags2 stages )
{
  if ( ( stages & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT ) != 0 )
    return true;
  struct Rule
  {
    VkAccessFlags2 access;
    VkPipelineStageFlags2 stages;
  };
  const std::array rules{
    Rule{ VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT },
    Rule{ VK_ACCESS_2_INDEX_READ_BIT, VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT },
    Rule{ VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
          VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT },
    Rule{ VK_ACCESS_2_UNIFORM_READ_BIT, ShaderStages },
    Rule{ VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, ShaderStages },
    Rule{ VK_ACCESS_2_SHADER_STORAGE_READ_BIT, ShaderStages },
    Rule{ VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ShaderStages },
    Rule{ VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT },
    Rule{ VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT },
    Rule{ VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
          VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT },
    Rule{ VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
          VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT },
    Rule{ VK_ACCESS_2_TRANSFER_READ_BIT, TransferStages },
    Rule{ VK_ACCESS_2_TRANSFER_WRITE_BIT, TransferStages },
  };
  VkAccessFlags2 remaining = access;
  for ( const Rule &rule : rules )
  {
    if ( ( access & rule.access ) == 0 )
      continue;
    if ( ( stages & rule.stages ) == 0 )
      return false;
    remaining &= ~rule.access;
  }
  return remaining == 0; // MEMORY_* bits only appear with ALL_COMMANDS above
}

constexpr VkAccessFlags2 WriteAccesses = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                         VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;

// Layout / access consistency for texture scopes.
bool LayoutMatchesAccess( VkImageLayout layout, VkAccessFlags2 access )
{
  switch ( layout )
  {
  case VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL:
  case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
  case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: return ( access & WriteAccesses ) == 0;
  case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return access == VK_ACCESS_2_TRANSFER_WRITE_BIT;
  case VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL:
    return ( access &
             ~( VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT ) ) == 0;
  case VK_IMAGE_LAYOUT_GENERAL: return true;
  default: return false;
  }
}

bool LegalFor( ResourceState state, ResourceKind kind )
{
  // A state is legal for a kind if some usage allows it (Validation.cpp rules).
  if ( kind == ResourceKind::Buffer )
    return Detail::IsStateAllowed( state, static_cast<BufferUsage>( 0x7Fu ) ) && state != ResourceState::Present;
  return Detail::IsStateAllowed( state, static_cast<TextureUsage>( 0x7Fu ) );
}

void CheckScope( const SyncScope &scope, ResourceKind kind, bool destination )
{
  CHECK( scope.stages != VK_PIPELINE_STAGE_2_NONE );
  CHECK( AccessSupportedByStages( scope.access, scope.stages ) );
  if ( kind == ResourceKind::Buffer )
  {
    CHECK( scope.layout == VK_IMAGE_LAYOUT_UNDEFINED );
  }
  else
  {
    if ( destination )
      CHECK( scope.layout != VK_IMAGE_LAYOUT_UNDEFINED );
    if ( scope.layout != VK_IMAGE_LAYOUT_UNDEFINED )
      CHECK( LayoutMatchesAccess( scope.layout, scope.access ) );
  }
}

} // namespace

TEST_CASE( "Every single state maps to a valid sync2 scope for its resource kinds", "[vulkan][barriers]" )
{
  for ( const ResourceKind kind : { ResourceKind::Buffer, ResourceKind::Texture } )
  {
    for ( const ResourceState state : AllStates )
    {
      CAPTURE( Detail::ToString( state ), kind == ResourceKind::Buffer ? "buffer" : "texture" );
      const std::optional<SyncScope> src = GetSourceScope( state, kind );
      const std::optional<SyncScope> dst = GetDestinationScope( state, kind );
      const bool legal = LegalFor( state, kind );
      CHECK( src.has_value() == legal );
      CHECK( dst.has_value() == legal );
      if ( src )
        CheckScope( *src, kind, false );
      if ( dst )
        CheckScope( *dst, kind, true );
      if ( src && dst && kind == ResourceKind::Texture )
        CHECK( src->layout == dst->layout ); // a state names exactly one layout
    }
  }
}

TEST_CASE( "Every legal state pair produces a valid barrier", "[vulkan][barriers]" )
{
  u32 pairs = 0;
  for ( const ResourceKind kind : { ResourceKind::Buffer, ResourceKind::Texture } )
  {
    std::vector<ResourceState> befores{ ResourceState::Undefined };
    for ( const ResourceState state : AllStates )
      if ( LegalFor( state, kind ) )
        befores.push_back( state );
    for ( const ResourceState before : befores )
    {
      for ( const ResourceState after : AllStates )
      {
        if ( !LegalFor( after, kind ) )
          continue;
        CAPTURE( Detail::ToString( before ), Detail::ToString( after ) );
        const std::optional<SyncScope> src = GetSourceScope( before, kind );
        const std::optional<SyncScope> dst = GetDestinationScope( after, kind );
        REQUIRE( src.has_value() );
        REQUIRE( dst.has_value() );
        CheckScope( *src, kind, false );
        CheckScope( *dst, kind, true );
        ++pairs;
      }
    }
  }
  CHECK( pairs > 100 );
}

TEST_CASE( "Undefined is a source only and discards contents", "[vulkan][barriers]" )
{
  const auto src = GetSourceScope( ResourceState::Undefined, ResourceKind::Texture );
  REQUIRE( src.has_value() );
  CHECK( src->layout == VK_IMAGE_LAYOUT_UNDEFINED );
  CHECK( src->access == VK_ACCESS_2_NONE );
  // ALL_COMMANDS chains with the swapchain-acquire wait and orders the layout
  // transition after earlier reads.
  CHECK( src->stages == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT );
  CHECK_FALSE( GetDestinationScope( ResourceState::Undefined, ResourceKind::Texture ).has_value() );
  CHECK_FALSE( GetDestinationScope( ResourceState::Undefined, ResourceKind::Buffer ).has_value() );
}

TEST_CASE( "Present maps to PRESENT_SRC with no access", "[vulkan][barriers]" )
{
  const auto dst = GetDestinationScope( ResourceState::Present, ResourceKind::Texture );
  REQUIRE( dst.has_value() );
  CHECK( dst->layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR );
  CHECK( dst->access == VK_ACCESS_2_NONE );
  CHECK_FALSE( GetDestinationScope( ResourceState::Present, ResourceKind::Buffer ).has_value() );
  // The acquire wait must cover every stage that can first touch a backbuffer.
  const auto rt = GetDestinationScope( ResourceState::RenderTarget, ResourceKind::Texture );
  const auto copy = GetDestinationScope( ResourceState::CopyDst, ResourceKind::Texture );
  CHECK( ( rt->stages & ~AcquireWaitStages ) == 0 );
  // ALL_TRANSFER is a separate bit that logically covers COPY/BLIT/RESOLVE/CLEAR.
  constexpr VkPipelineStageFlags2 transferStages = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT |
                                                   VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT;
  CHECK( ( AcquireWaitStages & VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT ) != 0 );
  CHECK( ( copy->stages & ~transferStages ) == 0 );
}

TEST_CASE( "Read states combine; write states are exclusive", "[vulkan][barriers]" )
{
  const auto readOnly =
      GetDestinationScope( ResourceState::ShaderResource | ResourceState::DepthRead, ResourceKind::Texture );
  REQUIRE( readOnly.has_value() );
  CHECK( readOnly->layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL );
  CHECK( ( readOnly->access & VK_ACCESS_2_SHADER_SAMPLED_READ_BIT ) != 0 );
  CHECK( ( readOnly->access & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT ) != 0 );

  const auto mixed =
      GetDestinationScope( ResourceState::ShaderResource | ResourceState::CopySrc, ResourceKind::Texture );
  REQUIRE( mixed.has_value() );
  CHECK( mixed->layout == VK_IMAGE_LAYOUT_GENERAL );

  const auto vertexIndex =
      GetDestinationScope( ResourceState::VertexBuffer | ResourceState::IndexBuffer, ResourceKind::Buffer );
  REQUIRE( vertexIndex.has_value() );
  CHECK( AccessSupportedByStages( vertexIndex->access, vertexIndex->stages ) );

  CHECK_FALSE(
      GetDestinationScope( ResourceState::RenderTarget | ResourceState::ShaderResource, ResourceKind::Texture ) );
  CHECK_FALSE( GetDestinationScope( ResourceState::CopyDst | ResourceState::CopySrc, ResourceKind::Buffer ) );
  CHECK_FALSE( GetSourceScope( ResourceState::Present | ResourceState::CopySrc, ResourceKind::Texture ) );
  CHECK_FALSE( GetDestinationScope( ResourceState::VertexBuffer, ResourceKind::Texture ) );
  CHECK_FALSE( GetDestinationScope( ResourceState::DepthWrite, ResourceKind::Buffer ) );
}

TEST_CASE( "Format table round-trips every RHI format", "[vulkan][formats]" )
{
  for ( u16 i = 1; i < std::to_underlying( Format::Count ); ++i )
  {
    const auto format = static_cast<Format>( i );
    CAPTURE( i );
    const VkFormat vk = ToVkFormat( format );
    CHECK( vk != VK_FORMAT_UNDEFINED );
    CHECK( FromVkFormat( vk ) == format );
  }
  CHECK( ToVkFormat( Format::Undefined ) == VK_FORMAT_UNDEFINED );
  CHECK( FromVkFormat( VK_FORMAT_R64_SFLOAT ) == Format::Undefined );
  CHECK( AspectMask( Format::D32Float ) == VK_IMAGE_ASPECT_DEPTH_BIT );
  CHECK( AspectMask( Format::D24UnormS8Uint ) == ( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT ) );
  CHECK( AspectMask( Format::BGRA8Srgb ) == VK_IMAGE_ASPECT_COLOR_BIT );
}
