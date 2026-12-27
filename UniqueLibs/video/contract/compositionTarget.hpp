#pragma once
#include "videoTypes.hpp"
namespace hc::video
{
    // Keep one per native widget. Detach before HWND destruction. Attach on the
    // GUI thread. A single surface may be bound to another target during handoff.
    class CompositionTarget
    {
      public:
        CompositionTarget();
        ~CompositionTarget();
        bool Attach(void *Window, Surface Handle);
        void Detach();

      private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace hc::video
