#include "VkFormats.hpp"

#include <array>
#include <utility>

namespace XV::RHI::Vulkan
{

namespace
{

// Indexed by Format; a static_assert below keeps it in step with the enum.
constexpr std::array<VkFormat, static_cast<std::size_t>( Format::Count )> FormatTable{
  VK_FORMAT_UNDEFINED,
  // 8-bit
  VK_FORMAT_R8_UNORM,
  VK_FORMAT_R8G8_UNORM,
  VK_FORMAT_R8G8B8A8_UNORM,
  VK_FORMAT_R8G8B8A8_SRGB,
  VK_FORMAT_B8G8R8A8_UNORM,
  VK_FORMAT_B8G8R8A8_SRGB,
  // 16-bit
  VK_FORMAT_R16_SFLOAT,
  VK_FORMAT_R16G16_SFLOAT,
  VK_FORMAT_R16G16B16A16_SFLOAT,
  VK_FORMAT_R16_UINT,
  // 32-bit
  VK_FORMAT_R32_SFLOAT,
  VK_FORMAT_R32G32_SFLOAT,
  VK_FORMAT_R32G32B32_SFLOAT,
  VK_FORMAT_R32G32B32A32_SFLOAT,
  VK_FORMAT_R32_UINT,
  VK_FORMAT_R32G32_UINT,
  VK_FORMAT_R32G32B32A32_UINT,
  // packed
  VK_FORMAT_A2B10G10R10_UNORM_PACK32,
  VK_FORMAT_B10G11R11_UFLOAT_PACK32,
  // depth / stencil
  VK_FORMAT_D16_UNORM,
  VK_FORMAT_D32_SFLOAT,
  VK_FORMAT_D24_UNORM_S8_UINT,
  VK_FORMAT_D32_SFLOAT_S8_UINT,
  // block compressed
  VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
  VK_FORMAT_BC1_RGBA_SRGB_BLOCK,
  VK_FORMAT_BC3_UNORM_BLOCK,
  VK_FORMAT_BC3_SRGB_BLOCK,
  VK_FORMAT_BC4_UNORM_BLOCK,
  VK_FORMAT_BC5_UNORM_BLOCK,
  VK_FORMAT_BC6H_UFLOAT_BLOCK,
  VK_FORMAT_BC7_UNORM_BLOCK,
  VK_FORMAT_BC7_SRGB_BLOCK,
  VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
  VK_FORMAT_ASTC_4x4_SRGB_BLOCK,
};
static_assert( FormatTable.back() == VK_FORMAT_ASTC_4x4_SRGB_BLOCK,
               "FormatTable must list every RHI Format in declaration order" );

} // namespace

VkFormat ToVkFormat( Format format ) noexcept
{
  const auto index = static_cast<std::size_t>( std::to_underlying( format ) );
  return index < FormatTable.size() ? FormatTable[index] : VK_FORMAT_UNDEFINED;
}

Format FromVkFormat( VkFormat format ) noexcept
{
  for ( std::size_t i = 1; i < FormatTable.size(); ++i )
  {
    if ( FormatTable[i] == format )
      return static_cast<Format>( i );
  }
  return Format::Undefined;
}

VkImageAspectFlags AspectMask( Format format ) noexcept
{
  const FormatInfo info = GetFormatInfo( format );
  VkImageAspectFlags mask = 0;
  if ( info.hasDepth )
    mask |= VK_IMAGE_ASPECT_DEPTH_BIT;
  if ( info.hasStencil )
    mask |= VK_IMAGE_ASPECT_STENCIL_BIT;
  return mask != 0 ? mask : VkImageAspectFlags{ VK_IMAGE_ASPECT_COLOR_BIT };
}

} // namespace XV::RHI::Vulkan
