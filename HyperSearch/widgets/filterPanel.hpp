#pragma once

/// 모듈
#include "facetList.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScrollArea>

namespace hc::search
{
    class FilterPanel final : public QScrollArea
    {
    public:
        explicit FilterPanel(QWidget* Parent);
        FacetList* List() const { return list_; }
    private:
        FacetList* list_;
    };
}
