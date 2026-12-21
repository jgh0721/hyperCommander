#include "stdafx.h"
#include "companionDialog.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include "UniqueLibs/qtDialogOutline.hpp"
#include <QProgressDialog>
#include <QPushButton>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcCompanionDialog,"hc.file.companionDialog")

namespace hc::meta
{
    using namespace storage;
    using namespace operations;
    using operations::FileOperation;
    namespace
    {
        QJsonObject options()
        {
            return settings::AppSettings().CommittedObject()["options"].toObject()["companions"].toObject();
        }
        template<class Function> auto background(QWidget* Parent,Function Work)
        {
            using T=std::invoke_result_t<Function>;
            QFutureWatcher<T> Watch;
            QProgressDialog Progress(QObject::tr("딸린 파일을 확인하고 있습니다…"),QString{},0,0,Parent);
            hc::ui::InstallDialogOutline(&Progress);
            Progress.setWindowModality(Qt::WindowModal);
            Progress.setMinimumDuration(500);
            Progress.setCancelButton(nullptr);
            QEventLoop Loop;
            QObject::connect(&Watch,&QFutureWatcherBase::finished,&Loop,&QEventLoop::quit);
            Watch.setFuture(QtConcurrent::run(std::move(Work)));
            Progress.setValue(0);
            if (!Watch.isFinished()) Loop.exec(QEventLoop::ExcludeUserInputEvents);
            return Watch.future().takeResult();
        }
    }

    CompanionChoice confirmCompanions(QWidget* Parent,CompanionPlan& Plan,FileOperation Op,bool Permanent,
        CompanionConflict& Policy,bool FixedPolicy)
    {
        if (Plan.empty()) return CompanionChoice::Omit;
        QDialog Dialog(Parent);
        Dialog.setObjectName("hc.companions.confirm");
        const auto Action=Op==FileOperation::Delete ? (Permanent ? QObject::tr("영구 삭제") : QObject::tr("휴지통으로 이동")) :
            Op==FileOperation::Rename ? QObject::tr("이름 바꾸기") : Op==FileOperation::Copy ? QObject::tr("복사") : QObject::tr("이동");
        Dialog.setWindowTitle(Action);
        auto* Layout=new QVBoxLayout(&Dialog);
        auto* Toggle = new QToolButton(&Dialog);
        Toggle->setObjectName("hc.companions.expand");
        Toggle->setCheckable(true);
        Toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        Layout->addWidget(Toggle, 0, Qt::AlignLeft);
        auto* Tree=new QTreeWidget(&Dialog);
        Tree->setObjectName("hc.companions.list");
        Tree->setColumnCount(Op==FileOperation::Delete ? 1 : 2);
        if (Op==FileOperation::Delete) Tree->setHeaderLabels({Action});
        else Tree->setHeaderLabels({QObject::tr("원본"),QObject::tr("대상")});
        Tree->setMinimumSize(560,220);
        Layout->addWidget(Tree);
        auto* Choices=new QComboBox(&Dialog);
        Choices->addItem(QObject::tr("묶음에 같은 번호 붙이기"),int(CompanionConflict::Number));
        Choices->addItem(QObject::tr("충돌한 묶음 건너뛰기"),int(CompanionConflict::Skip));
        if (Op!=FileOperation::Rename) Choices->addItem(QObject::tr("충돌한 파일 교체"),int(CompanionConflict::Replace));
        Choices->setCurrentIndex(Choices->findData(int(Policy)));
        Choices->setEnabled(!FixedPolicy);
        Choices->setVisible(Plan.conflicts_>0);
        Layout->addWidget(Choices);
        auto* Omit=new QCheckBox(QObject::tr("이번 작업만 딸린 파일 제외"),&Dialog);
        Omit->setObjectName("hc.companions.omit");
        Omit->setVisible(Plan.count_>0);
        Layout->addWidget(Omit);
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&Dialog);
        Buttons->button(QDialogButtonBox::Ok)->setText(Action);
        Buttons->button(QDialogButtonBox::Cancel)->setText(QObject::tr("취소"));
        if (Permanent) Buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
        Layout->addWidget(Buttons);
        CompanionPlan Preview;
        auto Refresh=[&] {
            Policy=CompanionConflict(Choices->currentData().toInt());
            Preview=Plan;
            const bool Valid=CompanionPlanner::Reserve(Preview,Policy,Op==FileOperation::Rename);
            Buttons->button(QDialogButtonBox::Ok)->setEnabled(Valid || Omit->isChecked());
            Tree->clear();
            for (const auto& Group:Preview.groups_) {
                auto* Root=new QTreeWidgetItem(Tree,{Group.primary_.path_,Group.skip_ ? QObject::tr("건너뜀") : Group.primary_.target_});
                for (const auto& Member:Group.members_)
                    new QTreeWidgetItem(Root,{Member.path_,Group.skip_ ? QObject::tr("건너뜀") : Member.target_});
            }
            for (const auto& Warning:Plan.warnings_) new QTreeWidgetItem(Tree,QStringList{Warning});
            Tree->expandAll();
            Tree->resizeColumnToContents(0);
        };
        QObject::connect(Choices,&QComboBox::currentIndexChanged,&Dialog,Refresh);
        QObject::connect(Omit,&QCheckBox::toggled,&Dialog,[&](bool Checked) {
            Choices->setEnabled(!FixedPolicy && !Checked); Tree->setEnabled(!Checked); Refresh();
        });
        Toggle->setChecked(Permanent || Op==FileOperation::Rename || !Plan.warnings_.isEmpty() || Plan.conflicts_);
        const auto ShowList = [Toggle, Tree, &Plan](bool Expanded) {
            Toggle->setArrowType(Expanded ? Qt::DownArrow : Qt::RightArrow);
            Toggle->setText((Expanded ? QObject::tr("파일 %1개 (+ 딸린 파일 %2개) · 목록 접기")
                                      : QObject::tr("파일 %1개 (+ 딸린 파일 %2개) · 목록 펼치기"))
                .arg(Plan.groups_.size()).arg(Plan.count_));
            Tree->setVisible(Expanded);
        };
        QObject::connect(Toggle, &QToolButton::toggled, Tree, ShowList);
        ShowList(Toggle->isChecked());
        Refresh();
        QObject::connect(Buttons,&QDialogButtonBox::accepted,&Dialog,&QDialog::accept);
        QObject::connect(Buttons,&QDialogButtonBox::rejected,&Dialog,&QDialog::reject);
        Dialog.resize(650,Dialog.sizeHint().height());
        if (!Dialog.exec()) return CompanionChoice::Cancel;
        if (Omit->isChecked() || !Plan.count_) return CompanionChoice::Omit;
        Plan=std::move(Preview);
        return CompanionChoice::Include;
    }

    Result<PreparedJob> prepareWithCompanions(QWidget* Parent,const FileOperationRequest& Request,
        const OperationContext& Context,int& Count)
    {
        const auto Options=options();
        if (!CompanionPlanner::Enabled(Options,Request.operation_) ||
            (Request.destination_.kind_!=LocatorKind::Local && Request.destination_.kind_!=LocatorKind::Smb) ||
            Request.approvedDestination_ || !CompanionPlanner::NeedsScan(Request)) return PrepareFileOperation(Request,Context);
        CompanionPlan Plan;
        auto Sources=background(Parent,[&] {
            auto Selection=CompanionPlanner::Sources(Request,Context);
            if (Selection.HasValue()) Plan=CompanionPlanner::Plan(CompanionPlanner::Inputs(Request,Selection.Value()),Request.operation_,Options);
            return Selection;
        });
        if (!Sources.HasValue()) return Sources.Failure();
        auto Policy=Request.conflict_==ConflictPolicy::Replace ? CompanionConflict::Replace :
            Request.conflict_==ConflictPolicy::Skip ? CompanionConflict::Skip : CompanionConflict::Number;
        if (Request.operation_==FileOperation::Rename) Policy=CompanionConflict::Number;
        const auto Choice=confirmCompanions(Parent,Plan,Request.operation_,Request.operation_==FileOperation::Delete &&
            Request.deleteMode_==DeleteMode::Permanent,Policy,Request.conflict_!=ConflictPolicy::Ask && Request.operation_!=FileOperation::Rename);
        if (Choice==CompanionChoice::Cancel) return Error{ErrorCategory::Cancelled,"companion-cancelled"};
        if (Choice==CompanionChoice::Omit) return PrepareFileOperation(Request,Context);
        Count=Plan.count_;
        const auto Journal=Request.operation_==FileOperation::Rename ? filetools::RenameJournalDirectory() : QString{};
        return background(Parent,[&] { return prepareCompanions(Request,Sources.Value(),Plan,Policy,Context,Journal); });
    }

    bool expandRename(QWidget* Parent,QList<filetools::RenameRow>& Rows)
    {
        const auto Options=options();
        if (!CompanionPlanner::Enabled(Options,FileOperation::Rename)) return true;
        auto Plan=background(Parent,[&] {
            QList<CompanionInput> Inputs;
            for (const auto& Row:Rows) Inputs.append({Row.source_.path_,Row.target_,Row.source_.directory_,int(Inputs.size())});
            return CompanionPlanner::Plan(Inputs,FileOperation::Rename,Options);
        });
        auto Policy=CompanionConflict::Number;
        const auto Choice=confirmCompanions(Parent,Plan,FileOperation::Rename,false,Policy);
        if (Choice==CompanionChoice::Cancel) return false;
        if (Choice==CompanionChoice::Omit) return true;
        auto Expanded=background(Parent,[&] { return companionRows(Plan,Rows); });
        if (!Expanded.HasValue()) return false;
        Rows=std::move(Expanded.Value());
        return true;
    }
}
