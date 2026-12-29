#pragma once
#include "commonLibs/document/documentHandlerResolver.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include "pluginHost/hostedViewerSession.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include <QPointer>
#include <QWidget>
#include <QJsonObject>
#include <functional>
#include <memory>
namespace hc::document {
// Worker-only bounded content probe shared by full-window and panel selection.
bool ProbeDocumentText(storage::IContentSource& Source, storage::OperationContext Context);
struct DocumentHandlerTarget {
    HandlerDescriptor descriptor_;
    QString executable_, arguments_;
    hc::plugins::PluginViewerOptions plugin_;
    // EXE handlers do not transfer authority to a materialized copy.
    bool productEditor_ = false;
    bool rhwpEditor_ = false;
    // Re-read the current approvals if the built-in viewer declines a single file.
    std::function<std::vector<hc::plugins::PluginViewerOptions>()> automaticViewers_;
};
struct DocumentHandlerCatalog {
    DocumentHandlerRegistry registry_;
    std::map<std::string, DocumentHandlerTarget> targets_;
    std::string defaultView_, defaultEdit_;
    bool preferBuiltinView_ = true, preferBuiltinEdit_ = true;
};
DocumentHandlerCatalog BuildDocumentHandlerCatalog(hc::settings::Repository& Settings, const QString& Directory, std::vector<DocumentHandlerTarget> Plugins = {});
// The registered viewers together with the built-in handlers. Building it reads every manifest, so Ctrl+Q, F3
// and the search window share the last one while the settings and the viewer files stay the same. GUI thread only.
std::shared_ptr<const DocumentHandlerCatalog> SharedHandlerCatalog(hc::settings::Repository& Settings);
DocumentHandlerTarget BuildPluginViewerTarget(const QString& Name, hc::plugins::PluginViewerOptions Options,
    const QStringList& RegisteredExtensions);
struct DocumentOpenRequest {
    DocumentIntent intent_ = DocumentIntent::View;
    std::vector<hc::plugins::HostedViewerSession::DocumentInput> documents_;
    std::function<bool()> stillCurrent_;
};
// Worker-only: narrow plugin candidates using application rules and the WLX
// SDK detect expression against each original provider revision, before menus.
storage::Result<HandlerSelection> ProbeDocumentHandlers(const DocumentHandlerCatalog& Catalog,
    const DocumentOpenRequest& Request, HandlerSelection Selection, storage::OperationContext Context, const QString& HiddenParent = {});
class DocumentOpenController final : public QObject {
    Q_OBJECT
public:
    using Catalog = std::function<DocumentHandlerCatalog()>;
    using Completion = std::function<void(bool, const QString&)>;
    using PluginLaunch = std::function<bool(const DocumentHandlerTarget&, std::vector<hc::plugins::HostedViewerSession::DocumentInput>, Completion)>;
    DocumentOpenController(QWidget* Main, Catalog Candidates, PluginLaunch Launch);
    ~DocumentOpenController() override;
    void SetMain(QWidget* Window);
    bool Drain(QWidget* Window);
    bool CanClose() const { return !leasedProcesses_ && pending_.isEmpty(); }
    std::function<QWidget*(const QString&)> owner_;
    std::function<void(QWidget*, std::function<void()>)> withOwner_;
    QString Capture(DocumentOpenRequest Request);
    bool Open(const QString& Token);
    void Cancel(const QString& Token);
    bool HasRequest(const QString& Token) const { return requests_.contains(Token); }
    static QStringList ProductEditorPrefix(const QStringList& Files);
    static QStringList Arguments(const QString& Template, const QStringList& Paths);
signals:
    void ConfigureRequested();
    void Finished(const QString& Token, const QString& Status, const QString& Reason);
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
private:
    bool selectHandler(const QString& Token, DocumentOpenRequest Request, HandlerSelection Selection, DocumentHandlerCatalog Catalog);
    void prepare(const QString& Token, DocumentOpenRequest Request, DocumentHandlerTarget Target, HandlerSelection Selection);
    void report(const QString& Token, const QString& Status, const QString& Reason = {});
    QPointer<QWidget> main_;
    QPointer<QWidget> probeAnchor_;
    Catalog catalog_;
    PluginLaunch launch_;
    QHash<QString, DocumentOpenRequest> requests_;
    QSet<QString> cancelled_;
    QHash<QString, std::shared_ptr<std::stop_source>> pending_;
    int leasedProcesses_ = 0;
};
}
