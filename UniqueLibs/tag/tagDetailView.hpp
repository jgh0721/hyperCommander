#pragma once
#include "tagView.hpp"
class QTableWidget;

namespace hc::tag
{
    class LyricsPage;
    class TagDetailView final : public CViewT
    {
        Q_OBJECT
    public:
        explicit TagDetailView(TagView* Source,QWidget* Parent=nullptr);
        QString Formats() const;
        QString StatusHint() const { return hint_; }
        TagView* Source() const { return source_; }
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
        void editRaw(bool Create,bool Remove=false);
        void refreshRaw();
        QPointer<TagView> source_;
        TagForm* form_;
        QString hint_;
        QLabel *count_,*art_;
        QTableWidget* raw_;
        QPlainTextEdit* technical_;
        LyricsPage* lyrics_;
        bool exif_=false;
        quint64 generation_=0;
    };
}
