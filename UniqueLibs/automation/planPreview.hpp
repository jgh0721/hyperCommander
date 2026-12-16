#pragma once
#include <QCoreApplication>

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "planExecutor.hpp"
#include <QWidget>
class QTableWidget;
class QHBoxLayout;

namespace hc::rules
{
    class PlanPreview final : public QWidget
    {
        Q_DECLARE_TR_FUNCTIONS(hc::rules::PlanPreview)
    public:
        explicit PlanPreview(QWidget* Parent);
        QStringList Show(const Plan* Work,const Report* Result=nullptr);
    private:
        QTableWidget* grid_;
        QHBoxLayout* filters_;
        QWidget* bar_;
    };

    QJsonArray History(const QString& Config,int Days=30);
    bool RecordRun(const QString& Config,const QString& Name,const QString& Actor,const Report& Result,bool Undo=false);
}
