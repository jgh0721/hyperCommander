#pragma once
#include "tagGridModel.hpp"
#include <QWidget>
class QLineEdit;
class QGridLayout;
class QVBoxLayout;
namespace fm::ui { class Button; class Label; class StarRating; }

namespace hc::tag
{
    class TagForm final : public QWidget
    {
        Q_OBJECT
    public:
        explicit TagForm(TagGridModel* Model,bool Vertical=false,QWidget* Parent=nullptr);
        void Bind(const QList<int>& Rows,bool Force=false);
        void SetQuickFields(const QStringList& Keys);
        void DisplayArt(const QImage& Image,const QString& Info,bool Enabled);
        void FocusFirst();
        bool FocusField(const QString& Key);
        bool StepField(int Delta);
        bool CancelField();
        bool ConfirmField();
        QString CurrentField() const;
        bool Valid() const { return invalid_.isEmpty(); }
        void SetDirty(bool Dirty);
    signals:
        void addRaw();
        void save();
        void revert();
        void artMenu();
        void extract();
        void replaceCover();
        void edited();
    private:
        void rebuild(const QStringList& Keys);
        void updateField(const QString& Key);
        void edit(const QString& Key,const QString& Text,bool Clear);
        QWidget* field(const QString& Key) const;
        QList<int> targets(const QString& Key) const;
        void beginEdit(const QString& Key);
        QString extra_,draft_;
        QHash<int,Values> previous_;
        TagGridModel* model_;
        QList<int> rows_;
        QGridLayout* inputs_;
        fm::ui::StarRating* rating_=nullptr;
        QWidget* artLinks_=nullptr;
        QMap<QString,QLineEdit*> edits_;
        QHash<QString,fm::ui::Label*> labels_;
        fm::ui::Label* unsupported_;
        QWidget* scroll_;
        QStringList keys_,quick_;
        QSet<QString> invalid_;
        fm::ui::Button *cover_,*more_,*save_,*revert_;
        fm::ui::Label *caption_,*notice_;
        bool extended_=false, vertical_=false;
    };
}
