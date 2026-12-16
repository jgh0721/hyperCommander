#pragma once
#include <QCoreApplication>

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "ruleDocument.hpp"
#include "planPreview.hpp"
#include <QDialog>
class QComboBox;
class QTabBar;
class QCheckBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QLabel;
class QTabWidget;

namespace hc::rules
{
    class RuleDialog final : public QDialog
    {
        Q_DECLARE_TR_FUNCTIONS(hc::rules::RuleDialog)
    public:
        RuleDialog(QWidget* Parent,Document Data,QString Name,QString Config);
        std::function<void(QStringList)> preview_;
        std::function<Options(std::stop_token)> options_;
        std::function<bool(const Document&,QByteArray)> save_;
        const Document& Data() const { return data_; }
        const std::optional<Plan>& Preview() const { return plan_; }
        bool EditScript() const { return editScript_; }
        void reject() override;
    private:
        void load(int Index);
        void select(int Index);
        void updateRow();
        void refresh();
        void simulate();
        void execute(QString Undo={});
        void history();
        void schedule();
        void busy(bool On);
        Document data_;
        QString name_,config_;
        bool registerAfter_=false, loading_=false, editable_=false, running_=false, editScript_=false;
        void rebuildConditions();
        void editCondition(int Index);
        bool confirm(Document& Candidate,bool Registration);
        int maximum_=5000,retention_=30;
        QJsonArray conditions_;
        QHBoxLayout* chips_;
        QTabBar *header_,*pages_;
        QComboBox* roots_;
        QAction* manual_;
        QCheckBox* cache_;
        QComboBox *conflict_,*write_;
        QLineEdit* dest_;
        QWidget* scope_;
        QLineEdit *source_,*pattern_,*title_,*tag_,*value_;
        QComboBox *action_,*missing_;
        QPushButton *restore_,*stop_,*run_;
        QWidget *editor_,*tools_;
        QLabel *status_,*warning_;
        QListWidget* list_;
        QTabWidget* tabs_;
        PlanPreview* view_;
        QPlainTextEdit* code_;
        QTableWidget* log_;
        std::optional<Plan> plan_;
        std::stop_source stopSource_;
    };
}
