#pragma once

#include "rhi_null/NullDevice.hpp"

#include <xv/rhi/RHI.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>
#include <vector>

namespace XV::Test
{

// Null device that captures validation messages instead of printing them.
struct NullFixture
{
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
  std::unique_ptr<RHI::Null::NullDevice> device;

  explicit NullFixture( u32 framesInFlight = 2 )
  {
    RHI::DeviceDesc desc;
    desc.backend = RHI::Backend::Null;
    desc.framesInFlight = framesInFlight;
    desc.messageCallback = [this]( RHI::MessageSeverity severity, std::string_view message )
    {
      if ( severity == RHI::MessageSeverity::Error )
        errors.emplace_back( message );
      else if ( severity == RHI::MessageSeverity::Warning )
        warnings.emplace_back( message );
    };
    auto created = RHI::Null::CreateNullDevice( desc );
    REQUIRE( created.has_value() );
    device = std::move( *created );
  }

  ~NullFixture()
  {
    if ( device )
      device->WaitIdle();
  }

  NullFixture( const NullFixture & ) = delete;
  NullFixture &operator=( const NullFixture & ) = delete;
  NullFixture( NullFixture && ) = delete;
  NullFixture &operator=( NullFixture && ) = delete;

  // Use the device through the public interface (as renderer code does) ...
  RHI::Device &Dev() { return *device; }
  // ... and the Null backend's inspection API where a test needs it.
  RHI::Null::NullDevice &Null() { return *device; }

  [[nodiscard]] bool HasError( std::string_view needle ) const
  {
    for ( const std::string &e : errors )
      if ( e.find( needle ) != std::string::npos )
        return true;
    return false;
  }

  // --- Common resources ---------------------------------------------------

  RHI::TextureHandle MakeRenderTarget( RHI::Format format = RHI::Format::RGBA8Unorm, u32 w = 64, u32 h = 64 )
  {
    auto t = device->CreateTexture( { .format = format,
                                      .extent = { w, h, 1 },
                                      .usage = RHI::TextureUsage::RenderTarget | RHI::TextureUsage::Sampled,
                                      .debugName = "rt" } );
    REQUIRE( t.has_value() );
    return *t;
  }

  RHI::TextureHandle MakeDepth( u32 w = 64, u32 h = 64 )
  {
    auto t = device->CreateTexture( { .format = RHI::Format::D32Float,
                                      .extent = { w, h, 1 },
                                      .usage = RHI::TextureUsage::DepthStencil,
                                      .debugName = "depth" } );
    REQUIRE( t.has_value() );
    return *t;
  }

  RHI::ShaderHandle MakeShader( RHI::ShaderStage stage )
  {
    static constexpr std::byte code[4]{};
    auto s = device->CreateShader( { .stage = stage, .code = code, .debugName = "shader" } );
    REQUIRE( s.has_value() );
    return *s;
  }

  RHI::PipelineHandle MakePipeline( RHI::Format color = RHI::Format::RGBA8Unorm,
                                    RHI::Format depth = RHI::Format::Undefined,
                                    std::span<const RHI::BindGroupLayoutHandle> layouts = {}, u32 pushConstants = 0 )
  {
    const RHI::ColorTargetState targets[] = { { .format = color } };
    auto p = device->CreateGraphicsPipeline( { .vertexShader = MakeShader( RHI::ShaderStage::Vertex ),
                                               .fragmentShader = MakeShader( RHI::ShaderStage::Fragment ),
                                               .bindGroupLayouts = layouts,
                                               .pushConstantSize = pushConstants,
                                               .colorTargets = targets,
                                               .depthStencilFormat = depth,
                                               .debugName = "pipeline" } );
    REQUIRE( p.has_value() );
    return *p;
  }
};

// Transitions `texture` from Undefined to RenderTarget in its own submission.
inline void ToRenderTarget( RHI::Device &device, RHI::TextureHandle texture )
{
  RHI::CommandList &cmd = device.BeginCommandList();
  cmd.Barrier( RHI::TextureBarrier{ texture, RHI::ResourceState::Undefined, RHI::ResourceState::RenderTarget } );
  REQUIRE( device.Submit( cmd ).has_value() );
}

template <typename T>
[[nodiscard]] std::size_t CountCommands( const std::vector<RHI::Null::Command> &log )
{
  std::size_t n = 0;
  for ( const auto &c : log )
    n += std::holds_alternative<T>( c ) ? 1u : 0u;
  return n;
}

} // namespace XV::Test
