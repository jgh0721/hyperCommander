#pragma once
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"
#include "UniqueLibs/components/componentManager.hpp"

namespace hc::meta
{
    class ExifToolBridge final
    {
    public:
        explicit ExifToolBridge(const components::ComponentManager& Manager);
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
