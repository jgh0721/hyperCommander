#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QHash>
#include <QPointer>
#include <QStringList>
namespace hc::document
{
class PreviewHelper;
// Hosts the window of a preview helper process: hc-markdown-render.exe by default, or another helper that
// speaks the same attach protocol (ready · attached · focus), such as hc-rst-preview.exe. The helper sits
// beside the application's executable.
class MarkdownProcessView final : public QWidget
{
    Q_OBJECT
  public:
    explicit MarkdownProcessView(QWidget *Parent = nullptr, bool Html = false);
    // Helper is the executable's base name. The last message of each type in Replayed is sent again, in that
    // order, whenever a helper attaches (the first start, or a restart after it stopped).
    MarkdownProcessView(const QString &Helper, const QStringList &Replayed, QWidget *Parent = nullptr);
    ~MarkdownProcessView() override;
    // After the server name and the token; for the next start.
    void SetArguments(const QStringList &Arguments) { arguments_ = Arguments; }
    // Starting a helper (a process and its Chromium) is most of the time a small document takes to show. A
    // reusable view leaves its running helper to the next view with the same helper and arguments; the helper
    // must answer "reset" by dropping everything of its document (tools/markdown/render, tools/rst/render).
    void SetReusable(bool Reusable) { reusable_ = Reusable; }
    // Starts a helper for the view that is about to open, unless one is waiting. Does nothing without an event loop.
    static void Prepare(const QString &Helper, const QStringList &Arguments = {});
    // Ends the helper that waits. A library holding this code calls it before it is unloaded.
    static void ReleaseIdle();
    // How long a helper waits for the next document. Tests shorten it.
    static void SetIdleLifetime(int Milliseconds);
    // The waiting helper's process id, 0 without one.
    static qint64 IdleProcessId();
    void Send(const QJsonObject &Message, bool StartIfNeeded = true);
    void Restart();
    void Stop();
    bool HasFocus() const;
    void FocusInput();
  signals:
    void Reported(const QJsonObject &Message);

  protected:
    void resizeEvent(QResizeEvent *) override;
    void focusInEvent(QFocusEvent *) override;

  private:
    friend class PreviewHelper;
    void start(bool Reuse = true);
    // The helper's page is ready: puts its window into this widget and sends what was asked for so far.
    bool attach();
    // The helper ended or never got ready. An empty message only stops it.
    void helperFailed(const QString &Message);
    // Now sizes the preview window synchronously (attachment only). Otherwise the helper is
    // asked to fit itself, so this thread never waits for the helper's busy GUI thread.
    void resizeChild(bool Now = false);
    PreviewHelper *process_ = nullptr;
    QString helper_;
    QStringList arguments_;
    // Replayed when the helper (re)attaches.
    QStringList replayed_;
    QHash<QString, QJsonObject> replay_;
    quintptr child_ = 0;
    bool focusRequested_ = false, reusable_ = false;
    // The helper is not beside the program and could not be copied there; Restart() tries again.
    bool missing_ = false;
};
} // namespace hc::document
