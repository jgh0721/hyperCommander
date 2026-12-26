#include "stdafx.h"
#include "imageQualityMenus.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QActionGroup>
#include <QCoreApplication>
#include <QKeySequence>

namespace hc::document
{
    namespace
    {
        QString Tr(const char* Text) { return QCoreApplication::translate("ImageQuality", Text); }
        QAction* Add(QMenu* Menu, const QString& Name, const QString& Text, std::function<void()> Run)
        {
            auto* Action = Menu->addAction(Text);
            Action->setObjectName(Name);
            // 메뉴가 닫힌 뒤에 실행한다. 창을 열거나 뷰를 바꾸는 항목이 메뉴의 마우스 처리 안에서 돌지 않게 한다.
            QObject::connect(Action, &QAction::triggered, Menu, [Run = std::move(Run)] { Run(); });
            return Action;
        }
        QAction* Check(QMenu* Menu, const QString& Name, const QString& Text, bool On, std::function<void()> Run)
        {
            auto* Action = Add(Menu, Name, Text, std::move(Run));
            Action->setCheckable(true);
            Action->setChecked(On);
            return Action;
        }
        QMenu* Sub(QMenu* Menu, const QString& Name, const QString& Text)
        {
            auto* Child = Menu->addMenu(Text);
            Child->menuAction()->setObjectName(Name);
            return Child;
        }
    }
    // 빠른 보기( Ctrl+Q )에는 진행을 보여 줄 상태 표시줄이 없고, 다음 파일로 가면 창이 사라진다. 변환해서 저장은 뷰어에서만 한다.
    static bool CanExport(const ImageQualityTarget* Target)
    {
        for (const QWidget* Widget = Target->SceneViewport(); Widget; Widget = Widget->parentWidget()) if (Widget->property("hc.compactPreview").toBool()) return false;
        return true;
    }
    QStringList CommonImageFilters() { return {QStringLiteral("auto"), QStringLiteral("lanczos3"), QStringLiteral("mitchellNetravali"), QStringLiteral("pixels")}; }
    QString ImageFilterDescription(const QString& Id)
    {
        if (Id == QLatin1String("auto")) return Tr("줄일 때 Lanczos3, 키울 때 Mitchell-Netravali");
        if (Id == QLatin1String("lanczos3")) return Tr("Lanczos3 · 가는 선과 작은 글자");
        if (Id == QLatin1String("mitchellNetravali")) return Tr("Mitchell-Netravali · 부드러운 사진");
        if (Id == QLatin1String("pixels")) return Tr("키울 때 화소를 네모 그대로 · 도트 그림");
        return {};
    }
    void FillImageFilterMenu(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command)
    {
        auto* Group = new QActionGroup(Menu);
        const auto Current = Target->QualityFilter().isEmpty() ? QStringLiteral("auto") : Target->QualityFilter();
        const auto Row = [&](QMenu* Into, const QString& Id, const QString& Text) {
            Group->addAction(Check(Into, QStringLiteral("imageFilter.") + Id, Text, Current == Id, [Target, Id] { Target->SetQualityFilter(Id); }));
        };
        const auto Applied = Target->QualityStatus().applied_;
        for (const auto& Id : CommonImageFilters())
            Row(Menu, Id, Id == QLatin1String("auto") && !Applied.isEmpty() && Current == Id ? Tr("%1 — 지금은 %2").arg(ImageFilterName(Id), Applied) : ImageFilterName(Id));
        auto* Advanced = Sub(Menu, QStringLiteral("imageFilter.advanced"), Tr("고급 필터"));
        for (const auto& Filter : ImageFilterRegistry::Filters())
            if (Filter.id_ != QLatin1String("pixels")) Row(Advanced, Filter.id_, Filter.label_);
        Menu->addSeparator();
        Add(Menu, QStringLiteral("imageFilter.compare"), Tr("나란히 비교…"), [Command] { Command(QStringLiteral("image.qualityCompare")); });
    }
    void FillImageUpscaleMenu(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command, const QJsonObject& Bindings)
    {
        auto& Settings = ImageUpscaleSettings::Instance();
        const auto Key = QKeySequence::fromString(Bindings[QStringLiteral("image.upscaleToggle")].toString(), QKeySequence::PortableText).toString(QKeySequence::NativeText);
        const bool Books = Target->IsBook(), On = Settings.Enabled(Books);
        Check(Menu, QStringLiteral("imageUpscale.use"), Key.isEmpty() ? Tr("AI 업스케일 사용") : Tr("AI 업스케일 사용") + QLatin1Char('\t') + Key, On,
            [Books, On] { ImageUpscaleSettings::Instance().SetEnabled(Books, !On); });
        Menu->addSeparator();
        auto* Models = new QActionGroup(Menu);
        for (const auto& Model : ImageUpscaler::Models()) {
            const auto Note = Model == QLatin1String("waifu2x") ? Tr("흑백 만화에 강함 · 느림") : Tr("빠름 · 기본값");
            Models->addAction(Check(Menu, QStringLiteral("imageUpscale.") + Model, ImageUpscaler::ModelName(Model) + QLatin1Char('\t') + Note, Settings.Options().model_ == Model,
                [Model] { ImageUpscaleSettings::Instance().SetModel(Model); }));
        }
        Menu->addSeparator();
        auto* Scales = new QActionGroup(Menu);
        for (const int Scale : {2, 3, 4})
            Scales->addAction(Check(Menu, QStringLiteral("imageUpscale.scale%1").arg(Scale), Tr("%1배").arg(Scale), Settings.Options().scale_ == Scale,
                [Scale] { ImageUpscaleSettings::Instance().SetScale(Scale); }));
        Menu->addSeparator();
        if (CanExport(Target)) Add(Menu, QStringLiteral("imageUpscale.export"), Tr("변환해서 저장…"), [Command] { Command(QStringLiteral("image.export")); });
        Add(Menu, QStringLiteral("imageUpscale.settings"), Tr("AI 업스케일 설정…"), [Command] { Command(QStringLiteral("image.upscaleSettings")); });
    }
    void FillImageAdjustmentMenu(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command)
    {
        const auto Value = Target->Adjustment();
        Add(Menu, QStringLiteral("imageAdjust.panel"), Tr("화질 패널 열기"), [Command] { Command(QStringLiteral("image.qualityPanelOpen")); });
        auto* Presets = Sub(Menu, QStringLiteral("imageAdjust.presets"), Tr("보정 모음"));
        auto* Group = new QActionGroup(Presets);
        Group->addAction(Check(Presets, QStringLiteral("imageAdjust.none"), Tr("없음"), Value.IsNeutral(), [Target] { Target->SetAdjustment({}); }));
        for (const auto& Preset : ImageAdjustmentPresets())
            Group->addAction(Check(Presets, QStringLiteral("imageAdjust.preset"), Preset.name_, !Value.IsNeutral() && Preset.value_.Key() == Value.Key(),
                [Target, Value = Preset.value_] { Target->SetAdjustment(Value); }));
        Presets->addSeparator();
        Add(Presets, QStringLiteral("imageAdjust.save"), Tr("지금 값을 저장…"), [Command] { Command(QStringLiteral("image.adjustmentSave")); })->setEnabled(!Value.IsNeutral());
        Add(Presets, QStringLiteral("imageAdjust.manage"), Tr("관리…"), [Command] { Command(QStringLiteral("image.adjustmentManage")); });
        Menu->addSeparator();
        Check(Menu, QStringLiteral("imageAdjust.grayscale"), Tr("회색조"), Value.grayscale_, [Target] {
            auto Next = Target->Adjustment(); Next.grayscale_ = !Next.grayscale_; Target->SetAdjustment(Next);
        });
        Check(Menu, QStringLiteral("imageAdjust.invert"), Tr("색 반전"), Value.invert_, [Target] {
            auto Next = Target->Adjustment(); Next.invert_ = !Next.invert_; Target->SetAdjustment(Next);
        });
        Menu->addSeparator();
        Add(Menu, QStringLiteral("imageAdjust.reset"), Tr("모두 처음 값으로"), [Target] { Target->SetAdjustment({}); })->setEnabled(!(Value == ImageAdjustment{}));
    }
    void AddImageQualityMenus(QMenu* Menu, ImageQualityTarget* Target, const ImageQualityCommand& Command, const QJsonObject& Bindings)
    {
        FillImageFilterMenu(Sub(Menu, QStringLiteral("imageQuality.filter"), Tr("보기 품질")), Target, Command);
        FillImageUpscaleMenu(Sub(Menu, QStringLiteral("imageQuality.upscale"), Tr("AI 업스케일")), Target, Command, Bindings);
        FillImageAdjustmentMenu(Sub(Menu, QStringLiteral("imageQuality.adjust"), Tr("화질 보정")), Target, Command);
        if (CanExport(Target)) Add(Menu, QStringLiteral("imageQuality.export"), Tr("변환해서 저장…"), [Command] { Command(QStringLiteral("image.export")); });
    }
}
