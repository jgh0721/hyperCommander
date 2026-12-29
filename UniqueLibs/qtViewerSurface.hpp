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
    void EnterPreview();
    void Pin();
    // 들어가서 고치지 않은 미리 보기를 다시 선택을 따라가게 한다. 문서는 그대로 둔다. 고친 내용이 있으면 false.
    bool Unpin();
    bool CanUnpin() const;
    void SetFullscreen(bool Active, const QString& Key = {});
    // 보기 방식을 바꾸는 메뉴(플러그인 고르기, 텍스트로 다시 열기, 인코딩). 도구 줄을 접어도 여기로 연다.
    QMenu* OptionsMenu() const;
    // 저장하지 않았지만 뷰어가 보관했다가 다시 열 수 있는 문서.
    std::optional<hc::ui::UnsavedDocument> Unsaved() const;
    // 뷰어가 마지막으로 알린 상태에 고쳤거나 저장 · 반영 중인 문서가 있다. 화면이 준비되기를 기다리지 않는다.
    bool HasChanges() const;
    // 저장하지 않은 것이 있어 닫으려면 사용자에게 물어야 한다. 묻지는 않는다.
    bool AsksToClose() const;
    // 고치던 문서의 이름. 저장하거나 압축 파일에 반영하는 중이면 빈 글자이며, 그때는 뷰어가 물어야 한다.
    QString DirtyName() const;
    // 창을 닫기 전에 뷰어의 답을 듣는다. 고친 것이 없는지 다시 확인하거나 고친 문서를 보관한다. false 면 사용자에게 물어야 한다.
    bool PrepareExit();
    enum class Exit { Waiting, Clean, Kept, Retry, Refused };
    Exit ExitState() const;
    // 보고 있는 문서와 편집 번호.
    std::optional<hc::ui::UnsavedItem> Content() const;
    // 들어갔거나 고친 문서다. 고친 것이 남았는지는 뷰어의 답을 받아야 안다.
    bool NeedsReply() const;
    // 창을 띄우지 않고 닫는다. 답이 올 때까지 되풀이해 부른다. Approved 는 버려도 된다고 답한 내용이고, 없으면 고친 것이 없을 때만 닫는다.
    hc::ui::CloseReply Retire(const std::optional<hc::ui::UnsavedItem>& Approved);
    // 답한 뒤에 고친 것이 없는지 뷰어에게 확인한다. 닫지는 않는다. 되풀이해 부르며, Closed 는 답한 그대로라는 뜻이다.
    hc::ui::CloseReply Check(const hc::ui::UnsavedItem& Approved);
    // RequestClose 와 Retire 에서 닫기로 한 것을 거둔다. 닫지 않기로 했을 때 부른다.
    void KeepOpen();
    // 보관해 둔 문서를 읽기가 끝났다. 열지 못했으면 Error 에 까닭을 적는다.
    bool Settled(QString& Error) const;
    // 도구 줄과 상태 글을 쓰지 않는다. 부르는 쪽이 같은 내용을 제 화면에 보인다.
    void SetBare();
    // A click or key in the plugin's window since the preview opened.
    bool WasInteracted() const;
    void ResumeFollowing(bool Automatic = false);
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
    void FollowSelectionRequested(bool Closed);
    void ActivityChanged(const QString& Text);
    void DocumentInfoChanged();
    void FullscreenRequested(bool Enter);
protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;
private:
    struct State;
    std::unique_ptr<State> state_;
    void reopen();
    void forgetSession();
    void poll();
    void present();
    void finishPresentation();
    void updateImage();
    QJsonObject activeDocument() const;
    // 뷰어가 지금 열어 둔 문서. 이쪽 화면이 준비되기 전에도 있고, 그때부터 고칠 수 있다.
    QJsonObject heldDocument() const;
    void find(bool Backward);
    void fail(const QString& Code);
    void refreshPluginMenu();
    std::vector<PluginViewerChoice> currentPreviewChoices() const;
};
