#pragma once
#include "contract/videoTypes.hpp"
namespace hc::video
{
    // W1 display probe, replaced by the engine session factory for playback.
    class TestPattern
    {
      public:
        TestPattern();
        ~TestPattern();
        Surface Create(QSize Size, bool Warp);
        QImage Draw(qint64 Frame);

      private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace hc::video
