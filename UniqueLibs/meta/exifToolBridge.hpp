#pragma once
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"
#include <memory>
#include <stop_token>

namespace hc::meta
{
    class ExifToolBridge final
    {
    public:
        ExifToolBridge();
        ~ExifToolBridge();
        QString WriteCopy(void* Copy, const QString& Format, const QString& Key, const QString& Value,
            std::stop_token Stop = {}, int TimeoutMs = 30000);
        QString WriteCopy(void* Copy, const QString& Format, const tag::FieldMap& Fields,
            std::stop_token Stop = {}, int TimeoutMs = 30000);
    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
