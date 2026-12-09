#pragma once

#include <fmwidgets/Card.h>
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
        Form->setContentsMargins(14, 10, 14, 12);
        Form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        Form->setHorizontalSpacing(14);
        Form->setVerticalSpacing(8);
        Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return Form;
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
            auto* Row = new QHBoxLayout;
            Row->addWidget(this, 1);
            auto* Buttons = new QVBoxLayout;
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
