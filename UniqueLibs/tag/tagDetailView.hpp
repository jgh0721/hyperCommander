#pragma once
#include "tagView.hpp"
class QTableWidget;
class QStackedWidget;
class QBoxLayout;

namespace hc::tag
{
    class LyricsPage;
    class ScreenLabel;
    class TagDetailView final : public CViewT
    {
        Q_OBJECT
    public:
        explicit TagDetailView(TagView* Source,QWidget* Parent=nullptr);
        QJsonObject CaptureView() const;
        void RestoreView(const QJsonObject& State);
        QString Formats() const;
        QString StatusHint() const { return hint_; }
        TagView* Source() const { return source_; }
        // 단독 모드의 상세 칸인지. 제목에 파일 이름을 적고, 다른 쪽은 '필드 더 보기' 메뉴로 옮긴다.
        void SetPane(bool On);
        // 원본이 어느 쪽 패널에 있는지 다시 적는다. 고치던 값은 건드리지 않는다.
        void ShowSource();
        void EnsureKeyboardFocusOnView() const override;
        void ApplyColorScheme(const TyColorScheme& Colors) override;
        void CloseView() override;
    signals:
        void closeRequested();
        void statusChanged();
    private:
        void refresh();
        void moreMenu();
        void showTabs();
        void editRaw(bool Create,bool Remove=false);
        void refreshRaw();
        QPointer<TagView> source_;
        TagForm* form_;
        QString hint_;
        ScreenLabel* title_;
        QLabel *count_,*art_;
        QStackedWidget* pages_;
        fm::ui::SegmentedControl* tabs_;
        QBoxLayout *header_,*root_;
        bool pane_=false;
        QTableWidget* raw_;
        QPlainTextEdit* technical_;
        LyricsPage* lyrics_;
        bool exif_=false;
        quint64 generation_=0;
    };
}
