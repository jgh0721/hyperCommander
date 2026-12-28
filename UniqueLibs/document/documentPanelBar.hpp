#pragma once

#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/SegmentedControl.h>
#include <QHBoxLayout>
#include <QLabel>
#include <QJsonArray>
#include <QPainter>
#include <QResizeEvent>
#include <functional>

namespace hc::document
{
    // 패널 탭에서는 문서의 도구와 공통 동작을 한 줄 안에 둔다. 좁은 패널에서도 모든 명령을 쓸 수 있어야 한다.
    class DocumentPanelBar final : public QWidget
    {
        using Button = fm::ui::Button;
        using Glyph = fm::ui::glyph::Glyph;
    public:
        DocumentPanelBar(QWidget* Parent, std::function<void(QString)> Run)
            : QWidget(Parent), run_(std::move(Run))
        {
            setObjectName("documentPanelBar");
            setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            setFixedHeight(40);
            auto* Row = new QHBoxLayout(this);
            Row->setContentsMargins(8, 8, 8, 8);
            Row->setSpacing(8);
            const auto Add = [&](QString Id, QString Text, int Width, Glyph Icon = Glyph::None) {
                auto* Item = new Button(this);
                Item->setObjectName("documentPanel." + Id);
                Item->setCompact(true);
                Item->setFixedSize(Width, 24);
                Item->setFocusPolicy(Qt::NoFocus);
                Item->setFont(fm::style::pixelFont(font(), 12));
                Item->setAccessibleName(Text);
                Item->setToolTip(Text);
                if (Icon == Glyph::None) Item->setText(Text);
                else { Item->setGlyph(Icon); Item->setIconSize(QSize(16, 16)); }
                connect(Item, &QPushButton::clicked, this, [this, Id] { run_(Id); });
                Row->addWidget(Item);
                return Item;
            };
            save_ = Add("saveDocument", tr("저장(&S)"), 56);
            undo_ = Add("undoDocument", tr("되돌리기"), 34, Glyph::Undo);
            reload_ = Add("reloadDocument", tr("다시 읽기"), 34, Glyph::Refresh);
            note_ = new QLabel(tr("저장하지 않은 변경 있음"), this);
            note_->setFont(fm::style::pixelFont(font(), 12));
            note_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            Row->addWidget(note_, 1);
            previous_ = Add("previous", tr("이전 쪽"), 34, Glyph::Back);
            next_ = Add("next", tr("다음 쪽"), 34, Glyph::Forward);
            out_ = Add("view.zoomOut", tr("축소"), 46);
            in_ = Add("view.zoomIn", tr("확대"), 46);
            find_ = Add("text.find", tr("찾기"), 46);
            mode_ = new fm::ui::SegmentedControl({tr("미리보기"), tr("소스"), tr("나란히")}, this);
            mode_->setObjectName("documentPanel.mode");
            mode_->setSegmentSize(fm::ui::SegmentedControl::Compact);
            mode_->setFixedSize(184, 24);
            mode_->setSingleTabStop(true);
            connect(mode_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this](int Index) {
                if (Index >= 0 && Index < modes_.size()) run_(modes_[Index]);
            });
            Row->addWidget(mode_);
            outline_ = Add("outline", tr("개요"), 42);
            outline_->setCheckable(true);
            editor_ = Add("editor", tr("HyperEditor로 열기(&O)"), 139);
            more_ = new Button(this);
            more_->setObjectName("documentPanel.more");
            more_->setCompact(true);
            more_->setFixedSize(34, 24);
            more_->setGlyph(Glyph::More);
            more_->setAccessibleName(tr("문서 명령 더 보기"));
            more_->setToolTip(more_->accessibleName());
            connect(more_, &QPushButton::clicked, this, &DocumentPanelBar::popup);
            Row->addWidget(more_);
            connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &DocumentPanelBar::theme);
            theme();
        }

        void Sync(const QString& Kind, const QString& Mode, bool HasOutline, bool Outline, bool Dirty,
            bool Write, bool Undo, bool Reload, bool Editor)
        {
            kind_ = Kind;
            hasOutline_ = HasOutline;
            save_->setEnabled(Write);
            undo_->setEnabled(Undo);
            reload_->setEnabled(Reload);
            editor_->setEnabled(Editor);
            outline_->setChecked(Outline);
            const QSignalBlocker Block(mode_);
            mode_->setCurrentIndex(qMax(0, int(modes_.indexOf(Mode))));
            dirty_ = Dirty;
            arrange();
        }

        QJsonArray Controls() const
        {
            QJsonArray Items;
            for (auto* Child : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
                if (!Child->isHidden() && Child->objectName().startsWith("documentPanel."))
                    Items.append(Child->objectName().section('.', 1));
            return Items;
        }

    protected:
        void resizeEvent(QResizeEvent* Event) override { QWidget::resizeEvent(Event); arrange(); }
        void paintEvent(QPaintEvent*) override
        {
            const auto& Colors = fm::style::themeColorsFor(this);
            QPainter Painter(this);
            Painter.fillRect(rect(), Colors[fm::style::Token::Surface]);
            Painter.fillRect(0, height() - 1, width(), 1, Colors[fm::style::Token::Line]);
        }

    private:
        void theme()
        {
            auto Palette = note_->palette();
            Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(this)[fm::style::Token::Fg2]);
            note_->setPalette(Palette);
            update();
        }
        void arrange()
        {
            const bool Narrow = width() < 585;
            const bool Pages = kind_ == "pdf" || kind_ == "epub" || kind_ == "xlsx" || kind_ == "pptx" || kind_ == "docx";
            const bool Image = kind_ == "image", Text = kind_ == "text";
            const bool Modes = kind_ == "markdown" || kind_ == "rst";
            const bool Edit = Modes || Text || Image || kind_ == "pdf" || kind_ == "sqlite";
            place(save_, Edit);
            place(undo_, Edit && kind_ != "sqlite" && width() >= 228);
            place(reload_, width() >= 190);
            place(previous_, Pages && !Narrow);
            place(next_, Pages && !Narrow);
            place(out_, (Image || kind_ == "pdf") && !Narrow);
            place(in_, (Image || kind_ == "pdf") && !Narrow);
            place(find_, Text && !Narrow);
            place(mode_, Modes && !Narrow);
            place(outline_, hasOutline_ && !Narrow);
            place(editor_, !Narrow);
            place(more_, Narrow);
            note_->setText(dirty_ && width() >= 750 ? tr("저장하지 않은 변경 있음") : QString{});
        }
        static void place(QWidget* Item, bool Shown) { if (Item->isHidden() == Shown) Item->setVisible(Shown); }
        void popup()
        {
            fm::ui::Menu Menu(this);
            const auto Add = [&](Button* Item) {
                if (!Item->isHidden()) return;
                auto* Action = Menu.addAction(Item->accessibleName(), Item, &QAbstractButton::click);
                Action->setEnabled(Item->isEnabled());
            };
            if (!save_->isHidden()) Add(undo_);
            Add(reload_);
            if (kind_ == "markdown" || kind_ == "rst")
                for (int I = 0; I < modes_.size(); ++I)
                    Menu.addAction(mode_->items()[I], this, [this, I] { run_(modes_[I]); });
            if (hasOutline_) Add(outline_);
            if (kind_ == "text") Add(find_);
            if (kind_ == "image" || kind_ == "pdf") { Add(out_); Add(in_); }
            if (kind_ == "pdf" || kind_ == "epub" || kind_ == "xlsx" || kind_ == "pptx" || kind_ == "docx") { Add(previous_); Add(next_); }
            Add(editor_);
            Menu.exec(more_->mapToGlobal(QPoint(0, more_->height())));
        }

        std::function<void(QString)> run_;
        const QStringList modes_{"preview", "source", "split"};
        QString kind_;
        bool hasOutline_ = false, dirty_ = false;
        Button *save_, *undo_, *reload_, *outline_, *editor_, *previous_, *next_, *out_, *in_, *find_, *more_;
        QLabel* note_;
        fm::ui::SegmentedControl* mode_;
    };
}
