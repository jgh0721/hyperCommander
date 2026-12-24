#pragma once
#include <fmwidgets/CalloutFrame.h>
#include <QPointer>
#include <QPersistentModelIndex>

class CGridView;
class CmpPanel;
class QLabel;
namespace hc::tag
{
    class TagView;
    class QuickTagPopup final : public fm::ui::CalloutFrame
    {
        Q_OBJECT
    public:
        QuickTagPopup(CmpPanel* Panel,CGridView* Grid,const QModelIndex& Cursor,const QStringList& Paths);
    protected:
        void closeEvent(QCloseEvent* Event) override;
        void keyPressEvent(QKeyEvent* Event) override;
    private:
        void advance(int Step);
        QModelIndex row() const;
        QString adjacent(int Step) const;
        void updateOrdinal();
        TagView* view_;
        QLabel* ordinal_;
        QPointer<CGridView> grid_;
        QPointer<CmpPanel> panel_;
        QPersistentModelIndex cursor_;
        QStringList paths_;
        bool prompting_=false;
    };
}
