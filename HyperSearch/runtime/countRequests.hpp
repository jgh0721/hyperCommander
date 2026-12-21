#pragma once

/// 모듈
#include "core/completionModel.hpp"
#include "indexSession.hpp"

namespace hc::search
{
    class CountRequests final : public QObject
    {
        Q_OBJECT
    public:
        explicit CountRequests(OpenIndex Open, QObject* Parent = nullptr);
        ~CountRequests() override;
        void Start(CountPlan Plan, SearchInput Base, QList<index::SearchRow> Rows = {}, bool Exhausted = false);
        void Cancel();

    signals:
        void counted(quint64 Generation, qsizetype Item, QString Count);
        void valuesReady(quint64 Generation, QStringList Values);
        void tagsUnavailable(quint64 Generation);

    private:
        OpenIndex open_;
        QTimer delay_;
        std::stop_source stop_;
        quint64 generation_ = 0;
    };
}
