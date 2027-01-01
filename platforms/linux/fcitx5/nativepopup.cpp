#include "nativepopup.hpp"
#include "waylandim_public.h"
#include "wl_surface.h"
#include "zwp_input_method_v2.h"
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontext.h>
#include <linux/input-event-codes.h>
#include <sys/stat.h>
#include <utility>
#include <wayland_public.h>

// ClassicUI also receives pointer events on this connection and looks up the
// WlSurface wrapper in wl_surface's user data. Keep the wrapper alive until
// the input popup role is destroyed. We only bind compositor version 3.
namespace fcitx::wayland {
const wl_surface_listener WlSurface::listener{
    .enter = [](void *, wl_surface *, wl_output *) {},
    .leave = [](void *, wl_surface *, wl_output *) {}};
WlSurface::WlSurface(wl_surface *s)
    : version_(wl_surface_get_version(s)), data_(s) {
  wl_surface_add_listener(s, &listener, this);
}
void WlSurface::destructor(wl_surface *s) { wl_surface_destroy(s); }
} // namespace fcitx::wayland

namespace finput {
struct NativePopup::Impl {
  zwp_input_method_v2 *im;
  wl_registry *registry;
  std::unique_ptr<fcitx::HandlerTableEntry<fcitx::WaylandConnectionClosed>>
      closed;
  wl_compositor *compositor = nullptr;
  wl_shm *shm = nullptr;
  wl_seat *seat = nullptr;
  wl_pointer *pointer = nullptr;
  std::unique_ptr<fcitx::wayland::WlSurface> wrapper;
  wl_surface *surface = nullptr;
  zwp_input_popup_surface_v2 *role = nullptr;
  std::function<void(Feedback)> action;
  int pending = -1;
  Paint frame{};
  bool over = false;
  int x = 0, y = 0;

  void position(wl_fixed_t px, wl_fixed_t py) {
    x = wl_fixed_to_int(px);
    y = wl_fixed_to_int(py);
  }
  uint32_t lastRight = 0;
  uint64_t lastSerial = 0;
  int lastX = 0, lastY = 0;
  void rightClick(uint32_t time) {
    if (!over)
      return;
    if (lastRight && time - lastRight <= 400 && lastSerial == frame.feedback.serial &&
        std::abs(x - lastX) <= 5 && std::abs(y - lastY) <= 5) {
      lastRight = 0;
      action({frame.feedback.serial, Action::ThemeGesture, 1});
      return;
    }
    lastRight = time;
    lastSerial = frame.feedback.serial;
    lastX = x;
    lastY = y;
  }
  void click() {
    if (!over)
      return;
    for (int i = 0; i < frame.count; ++i) {
      auto t = frame.targets[i];
      if (x >= t.x && x < t.x + t.w && y >= t.y && y < t.y + t.h) {
        auto callback = action;
        callback({frame.feedback.serial, t.action, t.index});
        return;
      }
    }
  }
  void capabilities(uint32_t caps) {
    if (!(caps & WL_SEAT_CAPABILITY_POINTER)) {
      if (pointer)
        wl_pointer_release(std::exchange(pointer, nullptr));
      over = false;
      return;
    }
    if (pointer)
      return;
    static const wl_pointer_listener events{
        .enter =
            [](void *d, wl_pointer *, uint32_t, wl_surface *s, wl_fixed_t x,
               wl_fixed_t y) {
              auto &p = *static_cast<Impl *>(d);
              p.over = s == p.surface;
              p.position(x, y);
            },
        .leave = [](void *d, wl_pointer *, uint32_t,
                    wl_surface *) { static_cast<Impl *>(d)->over = false; },
        .motion = [](void *d, wl_pointer *, uint32_t, wl_fixed_t x,
                     wl_fixed_t y) { static_cast<Impl *>(d)->position(x, y); },
        .button =
            [](void *d, wl_pointer *, uint32_t, uint32_t time, uint32_t button,
               uint32_t state) {
              if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED)
                static_cast<Impl *>(d)->rightClick(time);
              if (button == BTN_LEFT &&
                  state == WL_POINTER_BUTTON_STATE_PRESSED)
                static_cast<Impl *>(d)->click();
            },
        .axis =
            [](void *d, wl_pointer *, uint32_t, uint32_t axis,
               wl_fixed_t value) {
              auto &p = *static_cast<Impl *>(d);
              if (p.over && axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value) {
                auto callback = p.action;
                callback({p.frame.feedback.serial,
                          value > 0 ? Action::Next : Action::Previous, 0});
              }
            },
        .frame = [](void *, wl_pointer *) {},
        .axis_source = [](void *, wl_pointer *, uint32_t) {},
        .axis_stop = [](void *, wl_pointer *, uint32_t, uint32_t) {},
        .axis_discrete = [](void *, wl_pointer *, uint32_t, int32_t) {}};
    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &events, this);
  }
  void bind(uint32_t id, std::string_view iface, uint32_t version) {
    if (iface == "wl_compositor" && version >= 3 && !compositor)
      compositor = static_cast<wl_compositor *>(
          wl_registry_bind(registry, id, &wl_compositor_interface, 3));
    if (iface == "wl_shm" && !shm)
      shm = static_cast<wl_shm *>(
          wl_registry_bind(registry, id, &wl_shm_interface, 1));
    if (iface == "wl_seat" && version >= 5 && !seat) {
      seat = static_cast<wl_seat *>(
          wl_registry_bind(registry, id, &wl_seat_interface, 5));
      static const wl_seat_listener events{
          .capabilities =
              [](void *d, wl_seat *, uint32_t caps) {
                static_cast<Impl *>(d)->capabilities(caps);
              },
          .name = [](void *, wl_seat *, const char *) {}};
      wl_seat_add_listener(seat, &events, this);
    }
    draw();
  }
  explicit Impl(zwp_input_method_v2 *input, std::function<void(Feedback)> cb)
      : im(input), action(std::move(cb)) {
    auto *display = wl_proxy_get_display(reinterpret_cast<wl_proxy *>(im));
    registry = wl_display_get_registry(display);
    static const wl_registry_listener events{
        .global =
            [](void *d, wl_registry *, uint32_t id, const char *iface,
               uint32_t version) {
              static_cast<Impl *>(d)->bind(id, iface, version);
            },
        .global_remove = [](void *, wl_registry *, uint32_t) {}};
    wl_registry_add_listener(registry, &events, this);
  }
  void draw() {
    if (!shm || !compositor || pending < 0)
      return;
    if (!surface) {
      surface = wl_compositor_create_surface(compositor);
      wrapper = std::make_unique<fcitx::wayland::WlSurface>(surface);
      role = zwp_input_method_v2_get_input_popup_surface(im, surface);
      static const zwp_input_popup_surface_v2_listener events{
          [](void *, zwp_input_popup_surface_v2 *, int32_t, int32_t, int32_t,
             int32_t) {}};
      zwp_input_popup_surface_v2_add_listener(role, &events, this);
      wl_surface_set_buffer_scale(surface, pixelScale);
    }
    int w = frame.width * pixelScale, h = frame.height * pixelScale;
    auto *pool = wl_shm_create_pool(shm, pending, w * h * 4);
    close(std::exchange(pending, -1));
    auto *buffer =
        wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    // A mode indicator has no targets and must let pointer events through.
    auto *empty =
        frame.count ? nullptr : wl_compositor_create_region(compositor);
    wl_surface_set_input_region(surface, empty);
    if (empty)
      wl_region_destroy(empty);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(surface);
    wl_buffer_destroy(buffer);
  }
  void hide() {
    if (pending >= 0)
      close(std::exchange(pending, -1));
    if (surface) {
      // Unmap while the input-popup role still knows the old bounds. The
      // client's own redraw cannot clear pixels outside its window.
      wl_surface_attach(surface, nullptr, 0, 0);
      wl_surface_commit(surface);
    }
    if (role)
      zwp_input_popup_surface_v2_destroy(std::exchange(role, nullptr));
    wrapper.reset();
    surface = nullptr;
    over = false;
    frame = {};
  }
  ~Impl() {
    hide();
    if (pointer)
      wl_pointer_release(pointer);
    if (seat)
      wl_seat_release(seat);
    if (compositor)
      wl_compositor_destroy(compositor);
    if (shm)
      wl_shm_destroy(shm);
    wl_registry_destroy(registry);
  }
};

NativePopup::NativePopup() = default;
NativePopup::~NativePopup() = default;
void NativePopup::hide() {
  if (impl)
    impl->hide();
}
bool NativePopup::attach(fcitx::Instance &instance, fcitx::InputContext *ic,
                         std::function<void(Feedback)> action) {
  if (std::string_view(fcitx::Instance::version()) != "5.1.24")
    return false;
  auto *addon = instance.addonManager().addon("waylandim");
  if (!addon)
    return false;
  auto *input = fcitx::wayland::rawPointer(
      addon->call<fcitx::IWaylandIMModule::getInputMethodV2>(ic));
  if (!input)
    return false;
  if (!impl || impl->im != input) {
    auto *module = instance.addonManager().addon("wayland");
    if (!module)
      return false;
    impl = std::make_unique<Impl>(input, std::move(action));
    auto *display = wl_proxy_get_display(reinterpret_cast<wl_proxy *>(input));
    impl->closed =
        module->call<fcitx::IWaylandModule::addConnectionClosedCallback>(
            [this, display](const std::string &, wl_display *gone) {
              if (gone == display)
                impl.reset();
            });
  }
  return true;
}
void NativePopup::present(const Paint &frame, int file) {
  struct stat st{};
  if (!impl || frame.width < 1 || frame.width > 2560 || frame.height < 1 ||
      frame.height > 1600 || frame.count < 0 ||
      frame.count > maxPaintTargets || fstat(file, &st) ||
      st.st_size != frame.width * frame.height * 4 * pixelScale * pixelScale) {
    close(file);
    return;
  }
  if (impl->pending >= 0)
    close(impl->pending);
  impl->pending = file;
  impl->frame = frame;
  impl->draw();
}
} // namespace finput
