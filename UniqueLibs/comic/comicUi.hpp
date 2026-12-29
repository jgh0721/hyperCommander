#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicSession.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QTemporaryDir>
#include <QWidget>

class CGridView;
class CmpPanel;
class QFileSystemWatcher;
class QShortcut;

namespace hc::comic
{
    class ComicBar;
    class ComicDetailView;
    class ComicPopup;
    class ComicBatchWindow;
    class ComicBrowser;
    class ComicFinder;
    class ComicRunDialog;
    struct SaveRow;
    // The comic commands of one main window: opens the forms and starts the jobs.
    // One session at a time; it moves between the popup and the two panel places.
    class ComicUi final : public QObject
    {
        Q_OBJECT
    public:
        ComicUi(ComicHost* Host, QWidget* Main);
        ~ComicUi() override;
        bool CanInvoke(CmpPanel* Panel, const QString& Id) const;
        void Invoke(CmpPanel* Panel, const QString& Id, const QModelIndex& Cursor);
        // Without a place the settings decide.
        void Open(CmpPanel* Panel, const QStringList& Paths, std::optional<OpenPlace> Where = {}, bool Xml = false);
        // The window for several works: files and folders.
        void Find(const QStringList& Paths);
        void Remove(const QStringList& Paths);
        void Undo(const QStringList& Paths);
        // Asks about unsaved changes before the window closes.
        bool RequestClose();
        void EditBook(CGridView* Grid, const QString& Path, std::function<void()> Saved);
        ComicPopup* Popup() const;
        ComicBar* Bar() const;
        ComicDetailView* View() const;
        ComicBrowser* Browser() const;
        ComicBatchWindow* Window() const;
        ComicRunDialog* Saving() const;
    private:
        std::shared_ptr<ComicSession> begin();
        // The site in its window, or its search results read once by the program.
        // Window and Work: asked for by the window for several works.
        void browse(ComicFinder* Finder, const QString& Query, const QUrl& Page, bool Direct, ComicBatchWindow* Window = nullptr, int Work = -1);
        // The site, or a new lookup, for the books which were just opened.
        void afterReading(std::function<void(ComicFinder*)> Do);
        // The settings window, and what changed there for the open form.
        void openSettings();
        void adopt();
        // True when the rules changed.
        bool editRules(const QString& Name, QWidget* Parent);
        void save(const QList<SaveRow>& Rows, ComicBatchWindow* From);
        void openServices();
        void openPopup(CGridView* Grid, const QString& Path, std::shared_ptr<ComicSession> Session = {});
        void show(OpenPlace Where, CmpPanel* Source, const QStringList& Paths, std::shared_ptr<ComicSession> Session, bool Xml = false);
        // Takes the open place away; the session goes on.
        void leave();
        void closeBar();
        void focusPlace();
        // The panel places show what is selected in the source panel.
        void follow(CmpPanel* Source);
        void bind();
        void followNow();
        void editXml(const QString& Path);
        void readXml();
        void run(storage::Result<operations::PreparedJob> Job, const QString& Label, const QStringList& Paths, const QString& Success);
        ComicHost* host_;
        QWidget* main_;
        std::weak_ptr<ComicSession> session_;
        QPointer<ComicPopup> popup_;
        QPointer<ComicBar> bar_;
        QPointer<ComicDetailView> view_;
        QPointer<ComicBrowser> browser_;
        QPointer<ComicBatchWindow> window_;
        QPointer<ComicRunDialog> saving_;
        QPointer<CmpPanel> source_;
        QPointer<CGridView> grid_;
        QList<QMetaObject::Connection> panelLinks_, gridLinks_;
        QTimer followTimer_;
        QShortcut* switch_;
        // ComicInfo.xml files open in the editor, by their temporary path.
        std::unique_ptr<QTemporaryDir> scratch_;
        struct Edited { QString book_; QByteArray bytes_; };
        QHash<QString, Edited> edited_;
        QFileSystemWatcher* watcher_ = nullptr;
        QTimer editTimer_;
        std::stop_source stop_;
    };
    // Archives and folders of a selection, the rest is left out.
    QStringList BookPaths(const QStringList& Paths);
}
