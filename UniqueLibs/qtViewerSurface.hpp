#pragma once
#include "commonLibs/viewer/viewer.hpp"
#include "qtPluginViewerSurface.hpp"
#include "previewDocumentKey.hpp"
#include <QWidget>
#include <QUrl>
#include <QStringList>
#include <optional>

class QMenu;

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
    // 들어가서 고치지 않은 미리 보기를 다시 선택을 따라가게 한다. 문서는 그대로 둔다. 고친 내용이 있으면 false.
    bool Unpin();
    bool CanUnpin() const;
    void SetFullscreen(bool Active, const QString& Key = {});
    // 보기 방식을 바꾸는 메뉴(플러그인 고르기, 텍스트로 다시 열기, 인코딩). 도구 줄을 접어도 여기로 연다.
    QMenu* OptionsMenu() const;
    // 도구 줄과 상태 글을 쓰지 않는다. 부르는 쪽이 같은 내용을 제 화면에 보인다.
    void SetBare();
    // A click or key in the plugin's window since the preview opened.
    bool WasInteracted() const;
    void ResumeFollowing();
    void SetReturnKey(QKeyCombination Key);
    enum class PreviewMode { Default, Compact };
    struct DocumentInfo
    {
        QString kind_, encoding_, imageFormat_;
        QString path_, name_;
        bool dirty_ = false;
        QSize imageSize_;
        int current_ = 0, total_ = 0; // 쪽·슬라이드·시트는 1부터, 미제공은 0
        bool compact_ = false, fitted_ = false;
        bool reading_ = false; // 만화·웹툰처럼 쪽을 넘겨 보는 그림
        QStringList visibleChrome_;
        qreal devicePixelRatio_ = 0;
        bool operator==(const DocumentInfo&) const = default;
    };
    DocumentInfo CurrentDocument() const;
    // 문서 안에 키 입력이 있을 때 기능 키 막대에 보일 이 문서의 키. 내장 뷰어만 알려 준다.
    QList<hc::ui::DocumentKey> DocumentKeys() const;
    void RunDocumentKey(const QString& Id);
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
    void FullscreenRequested(bool Enter);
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
