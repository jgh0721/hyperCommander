#pragma once

/// UIs
#include "Components/cmpView.hpp"

/// 고유 라이브러리
#include "UniqueLibs/books/ui/bookPages.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QTimer>

class CmpPanel;
class CDocumentPage;
class CommandUiBridge;
namespace hc::books { class BookBinding; class BookService; }

class BookPanel final : public CViewT
{
    using Shelf = hc::books::ui::ShelfPage;
    using Info = hc::books::ui::BookInfoPage;
    using Selection = hc::books::ui::Selection;
    using Action = hc::books::ui::Action;
    using Work = hc::books::Work;
    using Volume = hc::books::Volume;
public:
    static BookPanel* Page(CViewT* View) { return dynamic_cast<BookPanel*>(View); }
    static BookPanel* Current(const CmpPanel* Panel);
    static bool IsBook(const QString& Kind) { return Kind == "books.shelf" || Kind == "books.info"; }
    static QString Label(const QString& Kind);
    static void Restore(CmpPanel* Panel, const QJsonObject& Saved);
    static void Sync(CmpPanel* Panel);
    static void BindDocument(CmpPanel* Panel, CDocumentPage* Page, const QJsonObject& View);
    static void Flush(CDocumentPage* Page);
    static void Open(CmpPanel* Into, Work Item, Volume Part, bool Preview = false, CDocumentPage* Replace = nullptr, bool Partial = false);
    static void ShowInfo(CmpPanel* Panel, Selection Target, bool Activate);
    static void Request(CmpPanel* Source, Action What, Work Item, Volume Part);
    static bool Active(const CmpPanel* Panel);
    static CmpPanel* Reader(CmpPanel* Panel);
    static void UpdateKeys(CmpPanel* Panel, QWidget* Bar);
    static QIcon Icon(const QJsonObject& View, const QWidget* Context);
    bool Wide() const;
    QString Category() const;
    static bool Execute(CmpPanel* Panel, const QString& Id);
    static bool Blocked(CmpPanel* Panel, const QString& Id);
    static bool Redirected(const QString& Id);
    static void RestoreCommands(CommandUiBridge* Bridge, CmpPanel* Panel);
    static void UpdateCommands(CmpPanel* Panel, CommandUiBridge* Bridge);
    void Bind(CmpPanel* Panel);
    void fail(const QString& Message);
    QJsonObject Capture() const;
    QString Kind() const { return shelf_ ? "books.shelf" : "books.info"; }
    QString Search() const;
    void SetSearch(const QString& Text);
    void EnsureKeyboardFocusOnView() const override;
    bool eventFilter(QObject* Watched,QEvent* Event) override;
    bool IsShelf() const { return shelf_ != nullptr; }
    QString left_, right_, notice_;
    ~BookPanel() override;
private:
    explicit BookPanel(const QJsonObject& Saved);
    void attach(hc::books::ui::BookPage* Page);
    Shelf* searchShelf() const;
    void refresh();
    void updateInfo();
    void action(Action What, Selection Target);
    void addFolder(bool Network);
    void saveFolders(QList<hc::books::Folder> Folders);
    void arrange(hc::books::Layout Layout);
    void scan(hc::books::Scan Value);
    static void configure(CDocumentPage* Page, Work Item, Volume Part, bool Preview);
    static bool enabled(CmpPanel* Panel, const QString& Id);
    static int install(CmpPanel* Into, CViewT* Page, const QString& Title, CViewT* Replace);
    static void edit(CmpPanel* Source, const Volume& Part);
    static void error(CmpPanel* Into, Work Item, Volume Part, bool Preview, CViewT* Replace);
    static void followOff(CmpPanel* Panel);
    QPointer<CmpPanel> owner_;
    hc::books::BookService& service_;
    Shelf* shelf_ = nullptr;
    Info* info_ = nullptr;
    Selection selection_;
    hc::books::Listing listing_;
    QTimer queryDelay_, followDelay_;
    quint64 query_ = 0;
    QHash<quint64,hc::books::ScanStatus> scans_;
    QSet<quint64> pending_;
    bool resumeLast_ = false;
};
