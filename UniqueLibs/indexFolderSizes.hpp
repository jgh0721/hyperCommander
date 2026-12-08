#pragma once
#include "folderSize.hpp"
#include "indexSearchSession.hpp"

namespace hc::folders
{
inline std::optional<QMap<QString, quint64>> NativeSizes(const QString& Parent, const std::vector<EntrySnapshot>& Targets, const OperationContext& Context,
    QString* Reason = nullptr)
{
    if (IsNetwork({LocatorKind::Local, Parent.toStdString()})) return {};
    index::IndexClient Client;
    if (!index::ReadyForSearch(Client, Parent, Context.stopToken_, Reason)) return {};
    QMap<QString, quint64> Sizes;
    for (size_t First = 0; First < Targets.size(); First += 256) {
        const auto Count = std::min<size_t>(256, Targets.size() - First);
        QByteArray Request;
        index::wire::AppendText(Request, Parent);
        index::wire::Append(Request, quint32(Count));
        for (size_t I = 0; I < Count; ++I)
            index::wire::AppendText(Request, QString::fromStdString(Targets[First + I].name_));
        const auto Reply = Client.Request(index::Message::FolderBatch, Request, 3000, Context.stopToken_);
        if (!Reply) return {};
        QByteArrayView Bytes(*Reply);
        for (size_t I = 0; I < Count; ++I) {
            quint8 Present = 0;
            if (!index::wire::Take(Bytes, Present) || Present > 1) return {};
            if (Present) {
                quint64 Size = 0;
                if (!index::wire::Take(Bytes, Size)) return {};
                Sizes.insert(QString::fromStdString(Targets[First + I].name_), Size);
            }
        }
        if (!Bytes.empty()) return {};
    }
    return Sizes;
}
}
