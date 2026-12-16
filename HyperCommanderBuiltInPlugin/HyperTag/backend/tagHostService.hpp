#pragma once
#include "../core/api.h"
#include "commonLibs/storage/storage.hpp"
#include <QJsonObject>
#include <QJsonArray>
#include <QHash>
#include <QUuid>
#include <Windows.h>

namespace hc::tag {
    class TagHostService final {
    public:
        bool Initialize(HMODULE Module, uintptr_t Heif = 0);
        storage::Result<QByteArray> Stream(const QJsonObject& Request, bool Close);
        storage::Result<QJsonObject> Probe() const;
        storage::Result<QJsonObject> WriteCopy(const QJsonObject& Request, storage::OperationContext Context);
        storage::Result<QJsonObject> Handle(const QJsonObject& Request, storage::OperationContext Context);
    private:
        struct Art { QByteArray data_; QJsonObject reference_; };
        QString epoch_ = QUuid::createUuid().toString(QUuid::Id128);
        QHash<QString,Art> pictures_;
        QString stream_, current_;
        qsizetype offset_ = 0, held_ = 0;
        uintptr_t heif_ = 0;
        const HcTagApi* api_ = nullptr;
        bool measure_ = false;
        int initialized_ = 0, released_ = 0, calls_ = 0;
    };
}
