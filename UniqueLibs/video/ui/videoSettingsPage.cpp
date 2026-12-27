#include "stdafx.h"
#include "videoSettingsPage.hpp"

/// 모듈
#include "subtitleDialog.hpp"
#include "videoControls.hpp"
#include <fmwidgets/Menu.h>
#include <fmstyle/ThemeManager.h>

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/DialogHeader.h>
#include <fmstyle/StylePaint.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    class SettingChoice final : public VideoChoice
    {
      public:
        void showPopup() override
        {
            if (menu_)
                return;
            auto Menu = CreateVideoMenu(this, width());
            menu_ = Menu;
            Menu->setObjectName("video.choiceMenu");
            Menu->setAttribute(Qt::WA_DeleteOnClose);
            for (int I = 0; I < count(); ++I)
            {
                auto Action = Menu->addAction(itemText(I));
                Action->setCheckable(true);
                Action->setChecked(I == currentIndex());
                connect(Action, &QAction::triggered, this, [this, I] {
                    setCurrentIndex(I);
                    emit activated(I);
                });
            }
            connect(Menu, &QMenu::aboutToHide, this, [this] {
                menu_ = nullptr;
                QComboBox::hidePopup();
            });
            Menu->popup(mapToGlobal(QPoint(0, height() + 8)));
        }
        void hidePopup() override
        {
            if (menu_)
                menu_->close();
            else
                QComboBox::hidePopup();
        }

      private:
        QPointer<QMenu> menu_;
    };
    VideoSettingsPage::VideoSettingsPage(QWidget *Parent) : QWidget(Parent)
    {
        setObjectName("hc.settings.video");
        auto Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(32, 24, 32, 24);
        auto Header = new fm::ui::DialogHeader;
        Header->setTitle(tr("동영상"));
        Header->setSubtitle(tr("빠른 보기(Ctrl+Q)와 뷰어(F3)의 재생, 자막, PIP 창을 설정합니다."));
        Header->setSubtitleWrap(true);
        Header->setMinimumHeight(48);
        Layout->addWidget(Header);
        columns_ = new QBoxLayout(QBoxLayout::LeftToRight);
        columns_->setSpacing(16);
        Layout->addLayout(columns_);
        auto Left = new QVBoxLayout;
        auto Right = new QVBoxLayout;
        Left->setSpacing(16);
        Right->setSpacing(16);
        columns_->addLayout(Left, 1);
        columns_->addLayout(Right, 1);
        auto Card = [](QVBoxLayout *Column, const QString &Title) {
            auto C = new fm::ui::Card(Title);
            Column->addWidget(C);
            auto Form = new QFormLayout(C);
            Form->setContentsMargins(16, 17, 16, 16);
            Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
            Form->setHorizontalSpacing(16);
            Form->setVerticalSpacing(8);
            Form->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
            return Form;
        };
        auto Form = Card(Left, tr("빠른 보기"));
        auto Field = [&](QString Key, QWidget *W, QString Title, QString Hint) {
            W->setObjectName("hc.settings.video." + Key);
            W->setAccessibleName(Title.isEmpty() ? qobject_cast<QCheckBox *>(W)->text() : Title);
            fields_ << W;
            auto L = VideoSecondaryLabel(Title);
            L->setBuddy(W);
            L->setFixedWidth(128);
            if (!Title.isEmpty())
                L->setFixedHeight(32);
            L->setWordWrap(true);
            auto Box = new QVBoxLayout;
            Box->setSpacing(4);
            Box->addWidget(W);
            Form->addRow(L, Box);
            auto Help = new fm::ui::Label(Hint, fm::ui::Label::Help);
            Help->setWordWrap(true);
            Help->setMinimumHeight(16);
            Box->addWidget(Help);
            Help->setVisible(!Hint.isEmpty());
            return Help;
        };
        using Options = QList<QPair<QString, QVariant>>;
        auto Combo = [&](QString Key, QString Title, Options List, QStringList Hints = QStringList{}) {
            auto C = new SettingChoice;
            C->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            C->setMinimumWidth(125);
            for (auto &O : List)
                C->addItem(O.first, O.second);
            auto Help = Field(Key, C, Title, Hints.value(0));
            connect(C, &QComboBox::currentIndexChanged, this, [this, C, Help, Hints](int I) {
                C->setToolTip(C->currentText());
                if (Hints.size() > 1)
                    Help->setText(Hints.value(I));
                changed();
            });
            return C;
        };
        auto Check = [&](QString Key, QString Text, bool Default = true, QString Hint = {}) {
            auto C = new QCheckBox(Text);
            C->setFixedHeight(Hint.isEmpty() ? 32 : 20);
            C->setProperty("initial", Default);
            Field(Key, C, {}, Hint);
            connect(C, &QCheckBox::toggled, this, &VideoSettingsPage::changed);
        };
        Combo("quickAction", tr("파일을 고르면"),
              {{tr("대표 장면에서 멈춰 있기"), "still"},
               {tr("소리 없이 바로 재생"), "mutedPlay"},
               {tr("바로 재생"), "play"}},
              {tr("목록에서 Ctrl+Alt+↑ 를 누르면 재생합니다."), tr("음소거를 풀면 소리가 나옵니다."),
               tr("파일을 고를 때마다 소리가 나옵니다.")});
        Options Percent;
        for (int N : {10, 0, 5, 20, 25, 50})
            Percent.append({tr("전체 길이의 %1%").arg(N), N});
        Combo("posterPercent", tr("대표 장면"), Percent);
        Form = Card(Left, tr("재생"));
        Combo("viewerStart", tr("뷰어에서 열면"),
              {{tr("바로 재생"), "play"}, {tr("대표 장면에서 멈춰 있기"), "still"}});
        Combo("atEnd", tr("영상이 끝나면"), {{tr("멈춤"), "stop"}, {tr("반복"), "repeat"}, {tr("다음 영상"), "next"}});
        Options Seconds;
        for (int N : {5, 1, 3, 10, 15, 30, 60})
            Seconds.append({tr("%1초").arg(N), N});
        Combo("stepSeconds", tr("← · → 간격"), Seconds);
        Combo("hardwareDecoding", tr("하드웨어 디코딩"), {{tr("자동"), "auto"}, {tr("끔"), "off"}});
        Check("resume", tr("본 위치를 기억해 이어 보기"), true, tr("5분보다 긴 영상만 기억합니다."));
        Check("pauseAudioPreview", tr("재생을 시작하면 오디오 미리 듣기 멈춤"));
        Left->addStretch();
        Form = Card(Right, tr("자막 · 오디오"));
        Combo("subtitleLanguages", tr("자막 언어"),
              {{tr("한국어, 영어 순서"), "ko,en"},
               {tr("영어, 한국어 순서"), "en,ko"},
               {tr("한국어"), "ko"},
               {tr("영어"), "en"},
               {tr("일본어"), "ja"},
               {tr("끔"), ""}},
              {tr("맞는 자막이 없으면 끔으로 시작합니다.")});
        Combo("audioLanguage", tr("오디오 언어"),
              {{tr("파일의 기본 트랙"), ""}, {tr("한국어"), "ko"}, {tr("영어"), "en"}, {tr("일본어"), "ja"}});
        Check("autoSubtitle", tr("이름이 같은 자막 파일 자동 연결"), true, "SRT · SMI · ASS · VTT");
        auto Sub = new fm::ui::Button(tr("자막 설정…"));
        Sub->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        auto StyleLabel = VideoSecondaryLabel(tr("자막 모양"));
        StyleLabel->setMinimumHeight(32);
        Form->addRow(StyleLabel, Sub);
        connect(Sub, &QPushButton::clicked, this, [this] {
            auto D = new SubtitleDialog(subtitle_, nullptr, this);
            D->setAttribute(Qt::WA_DeleteOnClose);
            connect(D, &QDialog::accepted, this, [this, D] {
                const auto Changes = D->Values();
                if (Changes.isEmpty()) return;
                subtitle_ = SubtitleDialog::Merged(subtitle_, Changes);
                changed();
            });
            D->open();
        });
        Form = Card(Right, tr("PIP 창"));
        Combo("pipOnExit", tr("프로그램을 끝내면"),
              {{tr("PIP 창도 닫기"), "close"}, {tr("PIP 창은 계속 재생"), "keep"}},
              {tr("본 위치는 기억합니다."), tr("PIP 창을 닫으면 재생도 끝납니다.")});
        Combo(
            "pipSize", tr("처음 크기"),
            {{tr("보통 · 480 × 270"), "normal"}, {tr("작게 · 320 × 180"), "small"}, {tr("크게 · 640 × 360"), "large"}});
        Combo("pipCorner", tr("처음 위치"),
              {{tr("오른쪽 아래"), "bottomRight"},
               {tr("왼쪽 아래"), "bottomLeft"},
               {tr("왼쪽 위"), "topLeft"},
               {tr("오른쪽 위"), "topRight"}});
        Check("pipTopmost", tr("항상 위"));
        Check("pipSnap", tr("화면 모서리에 붙이기"));
        Check("pipOnMinimize", tr("창을 최소화하면 PIP로 전환"), false);
        Right->addStretch();
        Layout->addStretch();
        Load({});
    }
    void VideoSettingsPage::resizeEvent(QResizeEvent *E)
    {
        QWidget::resizeEvent(E);
        columns_->setDirection(width() < 800 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    }
    void VideoSettingsPage::changed()
    {
        if (!loading_ && changed_)
            changed_();
    }
    void VideoSettingsPage::Load(const QJsonObject &Video)
    {
        loading_ = true;
        for (auto W : fields_)
        {
            auto V = Video[W->objectName().section('.', -1)];
            if (auto C = qobject_cast<QComboBox *>(W))
            {
                auto I = C->findData(V.toVariant());
                if (I < 0 && (V.isString() || V.isDouble()))
                {
                    C->addItem(V.toVariant().toString(), V.toVariant());
                    I = C->count() - 1;
                }
                C->setCurrentIndex(qMax(0, I));
                C->setToolTip(C->currentText());
            }
            else
                qobject_cast<QCheckBox *>(W)->setChecked(V.toBool(W->property("initial").toBool()));
        }
        subtitle_ = Video["subtitle"].toObject();
        setProperty("initialSubtitle", subtitle_);
        loading_ = false;
    }
    QJsonObject VideoSettingsPage::Save(QJsonObject Video) const
    {
        for (auto W : fields_)
        {
            auto C = qobject_cast<QComboBox *>(W);
            Video[W->objectName().section('.', -1)] =
                C ? QJsonValue::fromVariant(C->currentData()) : QJsonValue(qobject_cast<QCheckBox *>(W)->isChecked());
        }
        // 설정 창이 열린 동안 다른 창이 저장한 자막 항목은 유지한다.
        const auto Initial = property("initialSubtitle").toJsonObject();
        const auto Latest = Video.contains("subtitle") ? Video.value("subtitle").toObject() : Initial;
        Video["subtitle"] = SubtitleDialog::Merged(Latest, SubtitleDialog::Changes(Initial, subtitle_));
        return Video;
    }
} // namespace hc::video
