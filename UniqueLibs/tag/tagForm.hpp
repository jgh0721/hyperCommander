#pragma once
#include "tagGridModel.hpp"
#include <QWidget>
class QLineEdit;
class QGridLayout;
class QBoxLayout;
namespace fm::ui { class Button; class Label; class StarRating; }

namespace hc::tag
{
    class ScreenLabel;
    class TagForm final : public QWidget
    {
        Q_OBJECT
    public:
        explicit TagForm(TagGridModel* Model,bool Vertical=false,QWidget* Parent=nullptr);
        static QJsonObject CaptureRow(const TagRow& Row);
        static bool RestoreRow(TagRow& Row,const QJsonObject& Item);
        QJsonObject CaptureInput() const;
        void RestoreInput(const QJsonObject& Input);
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
        // 단독 모드의 상세 칸에서는 이름표를 오른쪽에 맞추고 입력 칸과 단추를 본문 크기로 키운다.
        void SetPane(bool On);
        bool Pane() const { return pane_; }
        bool Extended() const { return extended_; }
        void SetExtended(bool On);
        QWidget* MoreButton() const;
    signals:
        void moreRequested();
        void removeCover();
        void addRaw();
        void save();
        void revert();
        void artMenu();
        void extract();
        void replaceCover();
        void edited();
        void caretChanged();
    private:
        void rebuild(const QStringList& Keys);
        void updateField(const QString& Key);
        void edit(const QString& Key,const QString& Text,bool Clear);
        void applyFonts();
        QStringList parts(const QString& Key) const;
        QWidget* field(const QString& Key) const;
        QList<int> targets(const QString& Key) const;
        void beginEdit(const QString& Key);
        QString extra_,draft_;
        QHash<int,FieldMap> previous_;
        TagGridModel* model_;
        QList<int> rows_;
        QGridLayout* inputs_;
        fm::ui::StarRating* rating_=nullptr;
        QWidget *artLinks_=nullptr,*artButtons_=nullptr,*custom_=nullptr;
        QBoxLayout *body_=nullptr,*actions_=nullptr;
        QMap<QString,QLineEdit*> edits_;
        QHash<QString,fm::ui::Label*> labels_;
        fm::ui::Label* unsupported_;
        QWidget* scroll_;
        QStringList keys_,quick_;
        QSet<QString> invalid_;
        fm::ui::Button *cover_,*more_,*save_,*revert_;
        ScreenLabel *caption_,*notice_;
        bool extended_=false, vertical_=false, pane_=false;
    };
}
