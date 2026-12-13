#include <xv/platform/Window.hpp>

// GLFW must not pull in any graphics-API header (clean break, ADR-002).
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined( _WIN32 )
#  define GLFW_EXPOSE_NATIVE_WIN32
#elif defined( __APPLE__ )
#  define GLFW_EXPOSE_NATIVE_COCOA
#elif defined( __linux__ ) || defined( __FreeBSD__ )
#  define GLFW_EXPOSE_NATIVE_X11
#  define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#include <GLFW/glfw3native.h>

// Xlib defines object-like macros (None, Bool, Status, Always, ...) that collide
// with engine identifiers such as Modifiers::None.
#if defined( None )
#  undef None
#endif
#if defined( Always )
#  undef Always
#endif
#if defined( Bool )
#  undef Bool
#endif
#if defined( Status )
#  undef Status
#endif

#if defined( __APPLE__ )
#  include <objc/message.h>
#  include <objc/runtime.h>
#endif

#include <algorithm>
#include <utility>

namespace XV::Platform
{

namespace
{

// ---------------------------------------------------------------------------
// GLFW library lifetime: initialised by the first window, terminated with the
// last (fixes audit D1: the old guard never called glfwInit).
// ---------------------------------------------------------------------------

u32 s_glfwRefCount = 0;
std::string s_glfwLastError;

void GlfwErrorCallback( int code, const char *description )
{
  s_glfwLastError = std::string( "GLFW error " ) + std::to_string( code ) + ": " + ( description ? description : "" );
}

std::expected<void, std::string> AcquireGlfw()
{
  if ( s_glfwRefCount == 0 )
  {
    glfwSetErrorCallback( GlfwErrorCallback );
    s_glfwLastError.clear();
    if ( glfwInit() != GLFW_TRUE )
      return std::unexpected( s_glfwLastError.empty() ? std::string( "glfwInit failed" ) : s_glfwLastError );
  }
  ++s_glfwRefCount;
  return {};
}

void ReleaseGlfw()
{
  if ( s_glfwRefCount > 0 && --s_glfwRefCount == 0 )
    glfwTerminate();
}

Key TranslateKey( int key ) noexcept
{
  if ( key >= GLFW_KEY_A && key <= GLFW_KEY_Z )
    return static_cast<Key>( static_cast<int>( Key::A ) + ( key - GLFW_KEY_A ) );
  if ( key >= GLFW_KEY_0 && key <= GLFW_KEY_9 )
    return static_cast<Key>( static_cast<int>( Key::Num0 ) + ( key - GLFW_KEY_0 ) );
  if ( key >= GLFW_KEY_F1 && key <= GLFW_KEY_F12 )
    return static_cast<Key>( static_cast<int>( Key::F1 ) + ( key - GLFW_KEY_F1 ) );

  switch ( key )
  {
  case GLFW_KEY_ESCAPE: return Key::Escape;
  case GLFW_KEY_ENTER: return Key::Enter;
  case GLFW_KEY_TAB: return Key::Tab;
  case GLFW_KEY_BACKSPACE: return Key::Backspace;
  case GLFW_KEY_SPACE: return Key::Space;
  case GLFW_KEY_INSERT: return Key::Insert;
  case GLFW_KEY_DELETE: return Key::Delete;
  case GLFW_KEY_HOME: return Key::Home;
  case GLFW_KEY_END: return Key::End;
  case GLFW_KEY_PAGE_UP: return Key::PageUp;
  case GLFW_KEY_PAGE_DOWN: return Key::PageDown;
  case GLFW_KEY_LEFT: return Key::Left;
  case GLFW_KEY_RIGHT: return Key::Right;
  case GLFW_KEY_UP: return Key::Up;
  case GLFW_KEY_DOWN: return Key::Down;
  case GLFW_KEY_LEFT_SHIFT: return Key::LeftShift;
  case GLFW_KEY_RIGHT_SHIFT: return Key::RightShift;
  case GLFW_KEY_LEFT_CONTROL: return Key::LeftControl;
  case GLFW_KEY_RIGHT_CONTROL: return Key::RightControl;
  case GLFW_KEY_LEFT_ALT: return Key::LeftAlt;
  case GLFW_KEY_RIGHT_ALT: return Key::RightAlt;
  case GLFW_KEY_LEFT_SUPER: return Key::LeftSuper;
  case GLFW_KEY_RIGHT_SUPER: return Key::RightSuper;
  case GLFW_KEY_MINUS: return Key::Minus;
  case GLFW_KEY_EQUAL: return Key::Equal;
  case GLFW_KEY_LEFT_BRACKET: return Key::LeftBracket;
  case GLFW_KEY_RIGHT_BRACKET: return Key::RightBracket;
  case GLFW_KEY_BACKSLASH: return Key::Backslash;
  case GLFW_KEY_SEMICOLON: return Key::Semicolon;
  case GLFW_KEY_APOSTROPHE: return Key::Apostrophe;
  case GLFW_KEY_COMMA: return Key::Comma;
  case GLFW_KEY_PERIOD: return Key::Period;
  case GLFW_KEY_SLASH: return Key::Slash;
  case GLFW_KEY_GRAVE_ACCENT: return Key::GraveAccent;
  case GLFW_KEY_CAPS_LOCK: return Key::CapsLock;
  case GLFW_KEY_PRINT_SCREEN: return Key::PrintScreen;
  case GLFW_KEY_PAUSE: return Key::Pause;
  case GLFW_KEY_MENU: return Key::Menu;
  default: return Key::Unknown;
  }
}

Modifiers TranslateMods( int mods ) noexcept
{
  Modifiers out = Modifiers::None;
  if ( mods & GLFW_MOD_SHIFT )
    out = out | Modifiers::Shift;
  if ( mods & GLFW_MOD_CONTROL )
    out = out | Modifiers::Control;
  if ( mods & GLFW_MOD_ALT )
    out = out | Modifiers::Alt;
  if ( mods & GLFW_MOD_SUPER )
    out = out | Modifiers::Super;
  return out;
}

MouseButton TranslateButton( int button ) noexcept
{
  switch ( button )
  {
  case GLFW_MOUSE_BUTTON_LEFT: return MouseButton::Left;
  case GLFW_MOUSE_BUTTON_RIGHT: return MouseButton::Right;
  case GLFW_MOUSE_BUTTON_MIDDLE: return MouseButton::Middle;
  case GLFW_MOUSE_BUTTON_4: return MouseButton::X1;
  case GLFW_MOUSE_BUTTON_5: return MouseButton::X2;
  default: return MouseButton::Other;
  }
}

u32 ToU32( int value ) noexcept
{
  return static_cast<u32>( std::max( value, 0 ) );
}

#if defined( __APPLE__ )
// Makes the window's content view layer-hosting with a CAMetalLayer, the
// presentation target for Vulkan (VK_EXT_metal_surface) and Metal. Plain
// Objective-C runtime calls keep this a C++ translation unit.
void *CreateMetalLayer( void *nsWindow )
{
  using MsgId = id ( * )( id, SEL );
  using MsgSetId = void ( * )( id, SEL, id );
  using MsgSetBool = void ( * )( id, SEL, BOOL );
  using MsgGetDouble = double ( * )( id, SEL ); // CGFloat is double on 64-bit targets
  using MsgSetDouble = void ( * )( id, SEL, double );

  Class layerClass = objc_getClass( "CAMetalLayer" ); // QuartzCore
  if ( nsWindow == nullptr || layerClass == nullptr )
    return nullptr;
  id window = static_cast<id>( nsWindow );
  id view = reinterpret_cast<MsgId>( &objc_msgSend )( window, sel_registerName( "contentView" ) );
  id layer =
      reinterpret_cast<MsgId>( &objc_msgSend )( reinterpret_cast<id>( layerClass ), sel_registerName( "layer" ) );
  if ( view == nullptr || layer == nullptr )
    return nullptr;
  reinterpret_cast<MsgSetId>( &objc_msgSend )( view, sel_registerName( "setLayer:" ), layer );
  reinterpret_cast<MsgSetBool>( &objc_msgSend )( view, sel_registerName( "setWantsLayer:" ), YES );
  const double scale =
      reinterpret_cast<MsgGetDouble>( &objc_msgSend )( window, sel_registerName( "backingScaleFactor" ) );
  reinterpret_cast<MsgSetDouble>( &objc_msgSend )( layer, sel_registerName( "setContentsScale:" ), scale );
  return static_cast<void *>( layer );
}
#endif

} // namespace

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------

struct Window::Impl
{
  GLFWwindow *window = nullptr;
  WindowMode mode = WindowMode::Windowed;
  std::vector<Event> events;
  void *metalLayer = nullptr; // macOS: created on first GetNativeHandle(), owned by the content view

  ~Impl()
  {
    if ( window )
    {
      glfwDestroyWindow( window );
      ReleaseGlfw();
    }
  }

  static Impl &From( GLFWwindow *window ) { return *static_cast<Impl *>( glfwGetWindowUserPointer( window ) ); }

  void InstallCallbacks()
  {
    glfwSetWindowUserPointer( window, this );

    glfwSetWindowSizeCallback(
        window, []( GLFWwindow *w, int width, int height )
        { From( w ).events.emplace_back( Events::WindowResized{ ToU32( width ), ToU32( height ) } ); } );
    glfwSetFramebufferSizeCallback(
        window, []( GLFWwindow *w, int width, int height )
        { From( w ).events.emplace_back( Events::FramebufferResized{ ToU32( width ), ToU32( height ) } ); } );
    glfwSetWindowContentScaleCallback( window, []( GLFWwindow *w, float x, float y )
                                       { From( w ).events.emplace_back( Events::ContentScaleChanged{ x, y } ); } );
    glfwSetWindowCloseCallback( window,
                                []( GLFWwindow *w ) { From( w ).events.emplace_back( Events::CloseRequested{} ); } );
    glfwSetWindowIconifyCallback( window, []( GLFWwindow *w, int iconified )
                                  { From( w ).events.emplace_back( Events::Minimized{ iconified == GLFW_TRUE } ); } );
    glfwSetWindowFocusCallback( window, []( GLFWwindow *w, int focused )
                                { From( w ).events.emplace_back( Events::FocusChanged{ focused == GLFW_TRUE } ); } );
    glfwSetKeyCallback( window,
                        []( GLFWwindow *w, int key, int scancode, int action, int mods )
                        {
                          const KeyAction keyAction = action == GLFW_PRESS    ? KeyAction::Press
                                                      : action == GLFW_REPEAT ? KeyAction::Repeat
                                                                              : KeyAction::Release;
                          From( w ).events.emplace_back(
                              Events::KeyInput{ TranslateKey( key ), scancode, keyAction, TranslateMods( mods ) } );
                        } );
    glfwSetCharCallback( window, []( GLFWwindow *w, unsigned int codepoint )
                         { From( w ).events.emplace_back( Events::CharInput{ codepoint } ); } );
    glfwSetMouseButtonCallback( window,
                                []( GLFWwindow *w, int button, int action, int mods )
                                {
                                  From( w ).events.emplace_back( Events::MouseButtonInput{
                                      TranslateButton( button ), action == GLFW_PRESS, TranslateMods( mods ) } );
                                } );
    glfwSetCursorPosCallback( window, []( GLFWwindow *w, double x, double y )
                              { From( w ).events.emplace_back( Events::MouseMoved{ x, y } ); } );
    glfwSetScrollCallback( window, []( GLFWwindow *w, double dx, double dy )
                           { From( w ).events.emplace_back( Events::MouseScrolled{ dx, dy } ); } );
    glfwSetCursorEnterCallback( window, []( GLFWwindow *w, int entered )
                                { From( w ).events.emplace_back( Events::MouseEntered{ entered == GLFW_TRUE } ); } );
    glfwSetDropCallback( window,
                         []( GLFWwindow *w, int count, const char **paths )
                         {
                           Events::FilesDropped dropped;
                           for ( int i = 0; i < count; ++i )
                             dropped.paths.emplace_back( paths[i] );
                           From( w ).events.emplace_back( std::move( dropped ) );
                         } );
  }
};

// ---------------------------------------------------------------------------
// Window
// ---------------------------------------------------------------------------

std::expected<Window, std::string> Window::Create( const WindowConfig &config )
{
  if ( config.width == 0 || config.height == 0 )
    return std::unexpected( std::string( "Window: width and height must be non-zero" ) );

  if ( auto init = AcquireGlfw(); !init )
    return std::unexpected( "Window: failed to initialise GLFW: " + init.error() );

  glfwDefaultWindowHints();
  glfwWindowHint( GLFW_CLIENT_API, GLFW_NO_API ); // explicit APIs only, never a GL context
  glfwWindowHint( GLFW_VISIBLE, config.visible ? GLFW_TRUE : GLFW_FALSE );
  glfwWindowHint( GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE );
  glfwWindowHint( GLFW_SCALE_TO_MONITOR, GLFW_TRUE );

  int width = static_cast<int>( config.width );
  int height = static_cast<int>( config.height );
  GLFWmonitor *fullscreenMonitor = nullptr;

  if ( config.mode != WindowMode::Windowed )
  {
    GLFWmonitor *primary = glfwGetPrimaryMonitor();
    const GLFWvidmode *videoMode = primary ? glfwGetVideoMode( primary ) : nullptr;
    if ( !videoMode )
    {
      ReleaseGlfw();
      return std::unexpected( std::string( "Window: no primary monitor for fullscreen mode" ) );
    }
    width = videoMode->width;
    height = videoMode->height;

    if ( config.mode == WindowMode::Fullscreen )
    {
      fullscreenMonitor = primary;
      glfwWindowHint( GLFW_REFRESH_RATE, videoMode->refreshRate );
      glfwWindowHint( GLFW_AUTO_ICONIFY, GLFW_FALSE );
    }
    else // Borderless (fixes audit D4: was exclusive fullscreen)
    {
      glfwWindowHint( GLFW_DECORATED, GLFW_FALSE );
      glfwWindowHint( GLFW_RESIZABLE, GLFW_FALSE );
    }
  }

  GLFWwindow *window = glfwCreateWindow( width, height, config.title.c_str(), fullscreenMonitor, nullptr );
  if ( !window )
  {
    std::string message = "Window: failed to create window '" + config.title + "': " + s_glfwLastError;
    ReleaseGlfw();
    return std::unexpected( std::move( message ) );
  }

  if ( config.mode == WindowMode::BorderlessFullscreen )
  {
    int x = 0;
    int y = 0;
    glfwGetMonitorPos( glfwGetPrimaryMonitor(), &x, &y );
    glfwSetWindowPos( window, x, y );
  }

  auto impl = std::make_unique<Impl>();
  impl->window = window;
  impl->mode = config.mode;
  impl->InstallCallbacks();
  return Window( std::move( impl ) );
}

Window::Window( std::unique_ptr<Impl> impl ) noexcept : m_impl( std::move( impl ) )
{
}
Window::~Window() = default;
Window::Window( Window &&other ) noexcept = default;
Window &Window::operator=( Window &&other ) noexcept = default;

void Window::SetTitle( std::string_view title )
{
  const std::string terminated( title );
  glfwSetWindowTitle( m_impl->window, terminated.c_str() );
}

void Window::SetSize( WindowExtent size )
{
  glfwSetWindowSize( m_impl->window, static_cast<int>( std::max( size.width, 1u ) ),
                     static_cast<int>( std::max( size.height, 1u ) ) );
}

void Window::Show()
{
  glfwShowWindow( m_impl->window );
}
void Window::Hide()
{
  glfwHideWindow( m_impl->window );
}
void Window::RequestClose()
{
  glfwSetWindowShouldClose( m_impl->window, GLFW_TRUE );
}
bool Window::ShouldClose() const
{
  return glfwWindowShouldClose( m_impl->window ) == GLFW_TRUE;
}

std::vector<Event> Window::PollEvents()
{
  glfwPollEvents();
  return std::exchange( m_impl->events, {} );
}

WindowExtent Window::GetWindowSize() const
{
  int width = 0;
  int height = 0;
  glfwGetWindowSize( m_impl->window, &width, &height );
  return { ToU32( width ), ToU32( height ) };
}

WindowExtent Window::GetFramebufferSize() const
{
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize( m_impl->window, &width, &height );
  return { ToU32( width ), ToU32( height ) };
}

bool Window::IsMinimized() const
{
  return glfwGetWindowAttrib( m_impl->window, GLFW_ICONIFIED ) == GLFW_TRUE;
}

WindowMode Window::GetMode() const noexcept
{
  return m_impl->mode;
}

void *Window::GetLibraryHandle() const noexcept
{
  return m_impl ? m_impl->window : nullptr;
}

std::optional<NativeWindowHandle> Window::GetNativeHandle() const
{
#if defined( _WIN32 )
  return Win32WindowHandle{ glfwGetWin32Window( m_impl->window ), GetModuleHandleW( nullptr ) };
#elif defined( __APPLE__ )
  void *nsWindow = static_cast<void *>( glfwGetCocoaWindow( m_impl->window ) );
  if ( m_impl->metalLayer == nullptr )
    m_impl->metalLayer = CreateMetalLayer( nsWindow );
  return CocoaWindowHandle{ nsWindow, m_impl->metalLayer };
#elif defined( __linux__ ) || defined( __FreeBSD__ )
  switch ( glfwGetPlatform() )
  {
  case GLFW_PLATFORM_X11:
  {
    XlibWindowHandle handle;
    handle.display = static_cast<void *>( glfwGetX11Display() );
    handle.window = glfwGetX11Window( m_impl->window ); // XID (unsigned long) widens to u64
    return handle;
  }
  case GLFW_PLATFORM_WAYLAND:
    return WaylandWindowHandle{ static_cast<void *>( glfwGetWaylandDisplay() ),
                                static_cast<void *>( glfwGetWaylandWindow( m_impl->window ) ) };
  default: return std::nullopt;
  }
#else
  return std::nullopt;
#endif
}

} // namespace XV::Platform
