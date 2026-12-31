#pragma once
#include "paint.hpp"
#include <fcitx/instance.h>
#include <functional>
namespace finput {
class NativePopup {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  NativePopup();
  ~NativePopup();
  void hide();
  bool attach(fcitx::Instance &, fcitx::InputContext *,
              std::function<void(Feedback)>);
  void present(const Paint &, int file);
};
} // namespace finput
