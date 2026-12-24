#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QLocalServer>
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QTimer>
class QLocalSocket;
class QProcess;
namespace hc::document
{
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
    void start();
    void receive();
    // Now sizes the preview window synchronously (attachment only). Otherwise the helper is
    // asked to fit itself, so this thread never waits for the helper's busy GUI thread.
    void resizeChild(bool Now = false);
    QLocalServer server_;
    QPointer<QLocalSocket> socket_;
    QPointer<QProcess> process_;
    QByteArray input_;
    QString token_;
    QString helper_;
    QStringList arguments_;
    // Replayed when the helper (re)attaches.
    QStringList replayed_;
    QHash<QString, QJsonObject> replay_;
    QTimer startup_;
    quintptr child_ = 0;
    void *job_ = nullptr;
    bool ready_ = false, stopping_ = false, focusRequested_ = false;
    // The helper is not beside the program and could not be copied there; Restart() tries again.
    bool missing_ = false;
};
} // namespace hc::document
