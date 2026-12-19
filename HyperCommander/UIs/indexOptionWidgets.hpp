#pragma once

#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/Label.h>
#include <QCoreApplication>
#include <functional>
#include <fmwidgets/Switch.h>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QPalette>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>

namespace hc::index
{
    inline QString OptionName(QString Key) { return QStringLiteral("hc.settings.fileIndex.") + Key; }

    inline QVBoxLayout* OptionPage(QTabWidget* Tabs, const QString& Title, const QString& Key)
    {
        auto* Scroll = new QScrollArea;
        Scroll->setObjectName(OptionName(Key));
        Scroll->setFrameShape(QFrame::NoFrame);
        Scroll->setWidgetResizable(true);
        auto* Page = new QWidget;
        auto* Layout = new QVBoxLayout(Page);
        Layout->setSpacing(12);
        Layout->setContentsMargins(8, 10, 8, 12);
        Layout->setAlignment(Qt::AlignTop);
        Scroll->setWidget(Page);
        Tabs->addTab(Scroll, Title);
        return Layout;
    }

    inline QFormLayout* OptionCard(QVBoxLayout* Page, const QString& Title)
    {
        auto* Card = new fm::ui::Card(Title);
        Card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
        Page->addWidget(Card);
        auto* Form = new QFormLayout(Card);
        // 카드 여백 16 · 레이블 열 160 + 16 · 줄 간격 8(시안 hc-50-settings-15)
        fm::ui::setupCardForm(Form);
        Form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return Form;
    }

    // 카드 양식은 가로 · 세로 간격이 달라 QFormLayout::spacing() 이 -1 이다. 그 안에 넣은 줄 배치가 이 값을 물려받으면
    // 스타일이 간격을 주지 않아 입력 칸과 단추가 서로 붙는다. 칸 · 단추 줄은 간격을 직접 둔다(Carbon 8).
    inline QHBoxLayout* OptionRow(int Spacing = 8)
    {
        auto* Row = new QHBoxLayout;
        Row->setSpacing(Spacing);
        return Row;
    }

    inline QLabel* OptionHint(QFormLayout* Form, const QString& Text)
    {
        auto* Label = new fm::ui::Label(Text, fm::ui::Label::Help);
        Label->setWordWrap(true);
        Form->addRow(Label);
        return Label;
    }

    class IndexPathList final : public QListWidget
    {
        Q_DECLARE_TR_FUNCTIONS(hc::index::IndexPathList)
    public:
        IndexPathList(QFormLayout* Form, const QString& Key, bool Patterns, std::function<void()> Changed)
            : changed_(std::move(Changed))
        {
            setObjectName(OptionName(Key));
            setAcceptDrops(true);
            setDragDropMode(QAbstractItemView::DropOnly);
            setSelectionMode(QAbstractItemView::ExtendedSelection);
            setFixedHeight(100);
            auto* Row = OptionRow();
            Row->addWidget(this, 1);
            auto* Buttons = new QVBoxLayout;
            Buttons->setSpacing(8);
            Row->addLayout(Buttons);
            const auto Add = [&](const QString& Id, const QString& Title, auto Action) {
                auto* Button = new QPushButton(Title);
                Button->setObjectName(OptionName(Key + '.' + Id));
                connect(Button, &QPushButton::clicked, this, Action);
                Buttons->addWidget(Button);
            };
            Add("addFolder", tr("폴더 추가"), [this] { appendPath(QFileDialog::getExistingDirectory(this, tr("폴더 추가"))); });
            if (Patterns) Add("addPattern", tr("패턴 추가"), [this] {
                appendPath(QInputDialog::getText(this, tr("제외 패턴 추가"), tr("폴더 이름 또는 경로 패턴")));
            });
            Add("remove", tr("제거"), [this] {
                const auto Selected = selectedItems();
                for (auto* Item : Selected) delete takeItem(row(Item));
                if (!Selected.isEmpty()) changed_();
            });
            Buttons->addStretch();
            Form->addRow(Row);
        }
        void Load(const QJsonArray& Paths)
        {
            clear();
            for (const auto& Path : Paths) addItem(Path.toString());
        }
        void ShowExcludedFolders(const QStringList& Paths)
        {
            for (auto I = count(), First = includedCount(); I > First; --I) delete takeItem(I - 1);
            for (const auto& Path : Paths) {
                auto* Item = new QListWidgetItem(tr("제외 · %1").arg(QDir::toNativeSeparators(Path)), this, ExcludedItem);
                Item->setFlags(Qt::ItemIsEnabled);
                Item->setForeground(palette().brush(QPalette::PlaceholderText));
            }
        }
        QJsonArray Values() const
        {
            QJsonArray Paths;
            const auto Count = includedCount();
            for (int I = 0; I < Count; ++I) Paths.append(item(I)->text());
            return Paths;
        }
    protected:
        void changeEvent(QEvent* Event) override
        {
            QListWidget::changeEvent(Event);
            if (Event->type() == QEvent::PaletteChange)
                for (int I = includedCount(); I < count(); ++I)
                    item(I)->setForeground(palette().brush(QPalette::PlaceholderText));
        }
        void dragEnterEvent(QDragEnterEvent* Event) override
        {
            if (Event->mimeData()->hasUrls()) Event->acceptProposedAction();
        }
        void dragMoveEvent(QDragMoveEvent* Event) override
        {
            if (Event->mimeData()->hasUrls()) Event->acceptProposedAction();
        }
        void dropEvent(QDropEvent* Event) override
        {
            for (const auto& Url : Event->mimeData()->urls())
                if (Url.isLocalFile() && QFileInfo(Url.toLocalFile()).isDir()) appendPath(Url.toLocalFile());
            Event->acceptProposedAction();
        }
    private:
        enum { ExcludedItem = QListWidgetItem::UserType };
        int includedCount() const
        {
            auto Count = count();
            while (Count > 0 && item(Count - 1)->type() == ExcludedItem) --Count;
            return Count;
        }
        void appendPath(const QString& Path)
        {
            const auto Clean = Path.trimmed();
            if (Clean.isEmpty() || !findItems(Clean, Qt::MatchFixedString).isEmpty()) return;
            insertItem(includedCount(), Clean);
            changed_();
        }
        std::function<void()> changed_;
    };
}
