#pragma once
#include "commonLibs/viewer/viewer.hpp"
#include "qtPluginViewerSurface.hpp"
#include <QWidget>
#include <QUrl>
#include <QStringList>
#include <optional>

class QtViewerSurface final : public QWidget
{
    Q_OBJECT
public:
    struct PluginViewerChoice { QString id_, name_; hc::plugins::PluginViewerOptions options_; QStringList extensions_; };
    using ViewerChoices = std::function<std::vector<PluginViewerChoice>()>;
    enum class PluginViewerSelectionMode { Manual, Automatic, Force };
    using ViewerSelection = std::function<PluginViewerSelectionMode()>;
    // Service belongs to the GUI host and outlives this surface.
    explicit QtViewerSurface(hc::viewer::ViewerService& Service, QWidget* Parent = nullptr);
    ~QtViewerSurface() override;
    void ConfigurePlugins(QtPluginViewerController* Controller, ViewerChoices Choices, ViewerSelection Selection = {});
    void Open(std::shared_ptr<hc::storage::IContentSource> Source,
        hc::viewer::ViewerPurpose Purpose = hc::viewer::ViewerPurpose::FullViewer);
    void Close();
    bool RequestClose();
    bool IsPinned() const;
    void Pin();
    // A click or key in the plugin's window since the preview opened.
    bool WasInteracted() const;
    void ResumeFollowing();
    void SetReturnKey(QKeyCombination Key);
    enum class PreviewMode { Default, Compact };
    struct DocumentInfo
    {
        QString kind_, encoding_, imageFormat_;
        QSize imageSize_;
        int current_ = 0, total_ = 0; // 쪽·슬라이드·시트는 1부터, 미제공은 0
        bool compact_ = false, fitted_ = false;
        QStringList visibleChrome_;
        qreal devicePixelRatio_ = 0;
        bool operator==(const DocumentInfo&) const = default;
    };
    DocumentInfo CurrentDocument() const;
    void OpenPreview(std::shared_ptr<hc::storage::IContentSource> Source, std::vector<PluginViewerChoice> Choices,
        PreviewMode Mode = PreviewMode::Default);
    void Execute(const QString& Command);
    bool IsReady() const;
    // 현재 문서에 찾기 요청을 전달할 수 있을 때만 true다. 비동기 뷰어의 일치 수는 별도로 공개한다.
    bool FindPhrase(const QString& Phrase, Qt::CaseSensitivity Case = Qt::CaseInsensitive, bool WholeWords = false);
    std::optional<int> SearchCount() const;
    QString SelectedPluginName() const;
    hc::viewer::ViewerSnapshot Snapshot() const;
signals:
    void Presenting(const QString& SessionId);
    void Ready(const QString& SessionId);
    void Failed(const QString& Code);
    void LinkRequested(const QUrl& Url);
    void CloseRequested();
    void ReturnFocusRequested();
    void FollowSelectionRequested();
    void ActivityChanged(const QString& Text);
    void DocumentInfoChanged();
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
private:
    struct State;
    std::unique_ptr<State> state_;
    void reopen();
    void poll();
    void present();
    void finishPresentation();
    void updateImage();
    QJsonObject activeDocument() const;
    void find(bool Backward);
    void fail(const QString& Code);
    void refreshPluginMenu();
    std::vector<PluginViewerChoice> currentPreviewChoices() const;
};
