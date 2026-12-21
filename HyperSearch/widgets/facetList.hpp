#pragma once

/// 모듈
#include "core/facetCounter.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

class QAbstractButton;

namespace hc::search
{
    class FacetList final : public QWidget
    {
        Q_OBJECT
    public:
        explicit FacetList(QWidget* Parent);
        void SetGrip(int Width);
        void SetGroups(const Facets& Groups);
        void Update(const FacetCounts& Counts, const Selection& Selected);
    signals:
        void toggled(QString Group, QString Id);
        void cleared();

    private:
        class Entry;
        int right_ = 16;
        QList<Entry*> entries_;
        QAbstractButton* clear_ = nullptr;
        QWidget* summary_ = nullptr;
    };
}
