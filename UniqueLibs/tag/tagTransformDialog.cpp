#include "stdafx.h"
#include "tagTransformDialog.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "tagView.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"
#include "UniqueLibs/meta/companionDialog.hpp"
#include "UniqueLibs/meta/tagFields.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/renameMask.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QDir>
#include <QTableWidget>
#include <QRadioButton>
#include <QButtonGroup>
#include <QHeaderView>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagTransformDialog, "hc.tag.tagTransformDialog")

namespace hc::tag
{
    using namespace filetools;
    using namespace fm::ui;

    namespace {
        struct Preview : QDialog {
            QVBoxLayout* body_=new QVBoxLayout(this);
            QTableWidget* table_=new QTableWidget(0,3,this);
            Label* status_=new Label({},Label::Meta);
            Button* apply_=new Button(QObject::tr("적용"));
            Preview(QWidget* Owner,const QString& Title) : QDialog(Owner)
            {
                setWindowTitle(Title);
                setObjectName("tagTransform");
                setFont(fm::style::pixelFont(Owner->font(),13));
                resize(740,470);
                table_->setHorizontalHeaderLabels({QObject::tr("필드"),QObject::tr("원래 값"),QObject::tr("새 값")});
                table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
                table_->verticalHeader()->hide();
                table_->verticalHeader()->setDefaultSectionSize(qMax(26,table_->fontMetrics().height()+9));
                table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
                table_->setSelectionBehavior(QAbstractItemView::SelectRows);
                body_->addWidget(table_,1);
                auto* Buttons=new QHBoxLayout;
                Buttons->addWidget(status_,1);
                apply_->setRole(Button::Primary);
                Buttons->addWidget(apply_);
                auto* Cancel=new Button(QObject::tr("취소"));
                Buttons->addWidget(Cancel);
                body_->addLayout(Buttons);
                connect(Cancel,&Button::clicked,this,&QDialog::reject);
                connect(apply_,&Button::clicked,this,&QDialog::accept);
            }
            void add(const QString& Field,const QString& Old,const QString& New)
            {
                const int Row=table_->rowCount();
                table_->insertRow(Row);
                int Col=0;
                for (const auto& Text : {Field,Old,New}) {
                    auto* Item=new QTableWidgetItem(Text);
                    Item->setToolTip(Text);
                    table_->setItem(Row,Col++,Item);
                }
            }
        };
    }

    bool TagTransformDialog::Confirm(TagView* View)
    {
        Preview Dialog(View,QObject::tr("태그 저장 확인"));
        Dialog.apply_->setText(QObject::tr("저장"));
        Dialog.apply_->setObjectName("tagAccept");
        Dialog.table_->setSelectionMode(QAbstractItemView::NoSelection);
        struct Choice { int index_; QString key_; QRadioButton* radio_; };
        QList<Choice> Choices;
        QList<QButtonGroup*> Groups;
        const auto& Colors=fm::style::themeColorsFor(View);
        auto* Model=View->Model();
        QHash<QString,int> NameCounts;
        for (int I=0;I<Model->rowCount();++I) {
            const auto& Row=Model->Row(I);
            if (!Row.missing_ && Row.Dirty()) ++NameCounts[Row.name_.toCaseFolded()];
        }
        const auto Update=[&] {
            const bool Ready=std::all_of(Groups.cbegin(),Groups.cend(),[](auto* G){return G->checkedButton()!=nullptr;});
            Dialog.status_->setText(Ready ? QString() : QObject::tr("충돌 · 공통 필드와 원본 키 중 저장할 항목 하나를 선택하세요."));
            Dialog.apply_->setEnabled(Ready);
        };
        for (int I=0;I<Model->rowCount();++I) {
            const auto& R=Model->Row(I);
            if (R.missing_) continue;
            if (!R.pendingLrc_.isEmpty())
                Dialog.add(QObject::tr("싱크 가사 · ")+QFileInfo(R.LrcPath()).fileName(),{},R.pendingLrc_);
            const auto Keys=R.pending_.keys();
            QSet<QString> Grouped;
            auto Add=[&](const QString& Key,QButtonGroup* Group,QRadioButton*& Radio) {
                const int Row=Dialog.table_->rowCount();
                const auto Values=R.pending_.value(Key);
                const auto Name=Grouped.isEmpty() ? Caption(Key)+" · "+R.name_ : Caption(Key);
                Dialog.add(Group ? QString() : Name,FieldText(Key,R.original_.fields_.value(Key)),
                    Values.isEmpty() ? QObject::tr("<비움>") : FieldText(Key,Values));
                if (!Group) return;
                if (!Radio) {
                    Radio=new QRadioButton(Caption(Key));
                    Radio->setToolTip(R.name_+" · "+Caption(Key));
                    Radio->setAccessibleName(Radio->toolTip());
                    Group->addButton(Radio);
                    Dialog.table_->setCellWidget(Row,0,Radio);
                } else Dialog.table_->item(Row,0)->setText("    ↳ "+Caption(Key));
                for (int C=0;C<3;++C) {
                    auto* Item=Dialog.table_->item(Row,C);
                    Item->setBackground(Colors[fm::style::Token::WarnBg]);
                    Item->setForeground(Colors[fm::style::Token::Warn]);
                    Item->setToolTip(R.name_+" · "+Item->text());
                }
                Choices.append({I,Key,Radio});
            };
            // One physical key can represent multiple fields (DATE, TRCK, TPOS).
            // Traverse each connected component once and retain one entire side.
            QMap<QString,QStringList> Related;
            for (const auto& Raw : Keys) {
                if (!Raw.startsWith("tag.raw.")) continue;
                for (const auto& Key : Keys) if (RawAlias(Raw,Key)) {
                    Related[Raw].append(Key);
                    Related[Key].append(Raw);
                }
            }
            for (const auto& Root : Keys) {
                if (!Related.contains(Root) || Grouped.contains(Root)) continue;
                QStringList Queue{Root},Common,Original;
                Grouped.insert(Root);
                while (!Queue.isEmpty()) {
                    const auto Key=Queue.takeFirst();
                    (Key.startsWith("tag.raw.") ? Original : Common).append(Key);
                    for (const auto& Next : Related.value(Key)) if (!Grouped.contains(Next)) {
                        Grouped.insert(Next);
                        Queue.append(Next);
                    }
                }
                // 같은 필드가 여러 파일에서 충돌할 수 있으므로 각 선택 묶음에 파일 이름을 붙인다.
                const int Header = Dialog.table_->rowCount();
                const auto Label = NameCounts.value(R.name_.toCaseFolded()) > 1
                    ? QDir::toNativeSeparators(R.path_) : R.name_;
                Dialog.add(Label, {}, {});
                Dialog.table_->setSpan(Header, 0, 1, Dialog.table_->columnCount());
                auto* File = Dialog.table_->item(Header, 0);
                File->setToolTip(QDir::toNativeSeparators(R.path_));
                auto Font = Dialog.table_->font();
                Font.setWeight(QFont::DemiBold);
                File->setFont(Font);
                File->setBackground(Colors[fm::style::Token::Head]);
                auto* Group=new QButtonGroup(&Dialog);
                Groups.append(Group);
                QObject::connect(Group,&QButtonGroup::buttonToggled,&Dialog,Update);
                QRadioButton *Fields=nullptr,*Raw=nullptr;
                for (const auto& Key : Common) Add(Key,Group,Fields);
                for (const auto& Key : Original) Add(Key,Group,Raw);
            }
            QRadioButton* None=nullptr;
            for (const auto& Key : Keys) if (!Grouped.contains(Key)) Add(Key,nullptr,None);
        }
        if (!Dialog.table_->rowCount()) return true;
        Update();
        if (Dialog.exec()!=QDialog::Accepted || !Dialog.apply_->isEnabled()) return false;
        QSet<int> Changed;
        for (const auto& C : Choices) if (!C.radio_->isChecked()) {
            Model->Row(C.index_).pending_.remove(C.key_);
            Changed.insert(C.index_);
        }
        for (int I : Changed) Model->Notify(I);
        if (!Changed.isEmpty()) View->RefreshForm();
        return true;
    }

    void TagTransformDialog::Run(TagView* View,int Action)
    {
        const bool Rename=Action==1;
        auto* Model=View->Model();
        const auto Rows=View->Targets(Kind::All,Action==2 ? QStringLiteral("tag.track") : QString());
        const auto Excluded=View->Selected().size()-Rows.size();
        if (Rows.isEmpty()) return;
        const auto Title=QStringList{QObject::tr("파일 이름 → 태그"),QObject::tr("태그 → 이름"),QObject::tr("자동 번호")}.value(Action);
        if (Rename && View->Dirty() && !View->RequestClose()) return;
        RenamePlanInput Input;
        QHash<QString,int> Map;
        QStringList Discs;
        for (int I : Rows) {
            const auto& R=Model->Row(I);
            if (!R.detailed_ || R.original_.state_!=meta::ReadState::Hit || R.original_.truncated_) {
                hc::ui::MessageDialog::information(View,Title,QObject::tr("파일을 모두 읽은 뒤 다시 시도하세요."));
                return;
            }
            Discs.append(FieldText("tag.disc",R.Value("tag.disc")));
            if (Rename) {
                Input.sources_.append(Inspect(R.path_));
                Map.insert(Input.sources_.last().path_,I);
            }
        }
        if (Rename) {
            const auto Dir=QFileInfo(Input.sources_.first().path_).dir();
            for (const auto& Name : Dir.entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot))
                Input.existing_.insert(Name.toCaseFolded());
            Input.column_=[&](const QString& Id,const Entry& Source) {
                const auto& R=Model->Row(Map.value(Source.path_));
                return columns::TagCells(R.original_,{Id}).value(Id,columns::CellValue::Missing(columns::ValueState::Empty));
            };
        }

        Preview Dialog(View,Title);
        auto* Controls=new QHBoxLayout;
        const auto& FirstRow=Model->Row(Rows.first());
        auto* Mask=new QLineEdit(Rename && FirstRow.kind_==Kind::Video ?
            (FirstRow.Value("tag.video.episode").isEmpty() ? "[=tag.title] ([=tag.year])" :
                "[=tag.video.show] S[=tag.video.season]E[=tag.video.episode] [=tag.title]") : "[=tag.track] [=tag.title]");
        Mask->setObjectName("tagMask");
        auto* First=new QSpinBox;
        First->setRange(1,65535);
        auto* Reset=new QCheckBox(QObject::tr("디스크마다 다시 시작"));
        Reset->setChecked(true);
        auto* Total=new QCheckBox(QObject::tr("총 트랙 수도 변경"));
        Total->setChecked(true);
        Controls->addWidget(new Label(Action==2 ? QObject::tr("시작 번호") : QObject::tr("마스크")));
        Controls->addWidget(Mask,1);
        Controls->addWidget(First);
        Controls->addWidget(Reset);
        Controls->addWidget(Total);
        Dialog.body_->insertLayout(0,Controls);
        if (Excluded) Dialog.body_->insertWidget(0,new Label(QObject::tr("%1개 제외").arg(Excluded),Label::Summary));
        Mask->setVisible(Action!=2);
        First->setVisible(Action==2);
        Reset->setVisible(Action==2);
        Total->setVisible(Action==2);
        if (!Rename) Dialog.apply_->setText(QObject::tr("변경 대기에 추가"));
        QList<RenameRow> Plan;
        QMap<int,FieldMap> Changes;
        auto Rebuild=[&] {
            Dialog.table_->setRowCount(0);
            Plan.clear();
            Changes.clear();
            bool Ok=true;
            QString Error;
            const auto Numbers=NumberTracks(Reset->isChecked() ? Discs : QStringList(Discs.size(),QString{}),First->value());
            if (Rename) {
                Rules Rule;
                Rule.name_=Mask->text();
                Rule.extension_="[E]";
                Rule.conflict_=0;
                for (const auto& R : PlanRename(Input,Rule)) {
                    if (R.status_==RenameStatus::Unchanged) continue;
                    if (R.status_!=RenameStatus::Ok || !R.warnings_.isEmpty()) {
                        Ok=false;
                        Error=R.error_.isEmpty() ? R.warnings_.join(" · ") : R.error_;
                    }
                    Dialog.add(QObject::tr("파일 이름"),QFileInfo(R.source_.path_).fileName(),
                        R.error_.isEmpty() ? QFileInfo(R.target_).fileName() : R.error_);
                    Plan.append(R);
                }
            } else for (int N=0;N<Rows.size();++N) {
                const int I=Rows[N];
                const auto& R=Model->Row(I);
                QMap<QString,QString> Text;
                if (Action==0) {
                    auto Parsed=ParseTagMask(Mask->text(),QFileInfo(R.path_).completeBaseName());
                    if (Parsed) Text=*Parsed;
                } else {
                    Text["tag.track"]=QString::number(Numbers[N].first);
                    if (Total->isChecked()) Text["tag.trackTotal"]=QString::number(Numbers[N].second);
                }
                if (Text.isEmpty()) {
                    Ok=false;
                    Error=QObject::tr("파일 이름과 마스크를 확인하세요.");
                    Dialog.add(QObject::tr("파일 이름"),R.name_,Error);
                    continue;
                }
                for (auto It=Text.cbegin();It!=Text.cend();++It) {
                    const auto Key=It.key();
                    const auto Parsed=ParseField(Key,It.value());
                    if (!Supports(R.path_,Key)) continue;
                    if (!Parsed) {
                        Ok=false;
                        Error=QObject::tr("형식 또는 값 오류 · %1").arg(Key);
                        Dialog.add(Key,R.name_,Error);
                        continue;
                    }
                    if (*Parsed==R.Value(Key)) continue;
                    Changes[I][Key]=*Parsed;
                    Dialog.add(Caption(Key)+" · "+R.name_,FieldText(Key,R.Value(Key)),FieldText(Key,*Parsed));
                }
            }
            Dialog.apply_->setEnabled(Ok && Dialog.table_->rowCount()>0);
            Dialog.status_->setText(Ok ? QObject::tr("변경 %1개").arg(Dialog.table_->rowCount()) : Error);
        };
        QObject::connect(Mask,&QLineEdit::textChanged,&Dialog,Rebuild);
        QObject::connect(First,&QSpinBox::valueChanged,&Dialog,Rebuild);
        QObject::connect(Reset,&QCheckBox::toggled,&Dialog,Rebuild);
        QObject::connect(Total,&QCheckBox::toggled,&Dialog,Rebuild);
        Rebuild();
        if (Dialog.exec()!=QDialog::Accepted || !Dialog.apply_->isEnabled()) return;
        if (Rename) {
            auto Reserved=Plan;
            if (!meta::expandRename(View,Reserved)) return;
            if (Reserved.size()!=Plan.size() || !std::equal(Reserved.begin(),Reserved.end(),Plan.begin(),
                [](const RenameRow& A,const RenameRow& B) {return A.source_.path_==B.source_.path_ && A.target_==B.target_;})) {
                Preview Check(View,Title);
                for (const auto& R : Reserved) Check.add(QObject::tr("파일 이름"),R.source_.path_,R.target_);
                if (Check.exec()!=QDialog::Accepted) return;
            }
            Plan=Reserved;
        }
        for (int I : Rows) if (!meta::Service::Current(Model->Row(I).original_.key_)) {
            hc::ui::MessageDialog::warning(View,Title,QObject::tr("미리 본 뒤 원본이 바뀌었습니다. 다시 읽어 주세요."));
            return;
        }
        if (!Rename) {
            for (auto It=Changes.cbegin();It!=Changes.cend();++It) Model->Apply({It.key()},It.value());
            View->RefreshForm();
            return;
        }
        auto Job=PrepareBatchRename(RenameJournalDirectory(),Plan);
        if (!Job.HasValue()) { hc::ui::MessageDialog::warning(View,Title,ui::ErrorText(Job.Failure())); return; }
        auto Jobs=operations::FileJobService::Acquire(operations::FileJobService::Events(),true,true,2);
        auto Result=Jobs->Submit(std::move(Job.Value()));
        if (!Result.HasValue()) { hc::ui::MessageDialog::warning(View,Title,ui::ErrorText(Result.Failure())); return; }
        View->BatchStarted();
        const auto Finish=qScopeGuard([View]{View->BatchFinished();});
        auto& Future=Result.Value().completion_;
        while (Future.wait_for(std::chrono::milliseconds(15))!=std::future_status::ready)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents,10);
        if (Future.get().snapshot_.state_!=operations::JobState::Completed) {
            hc::ui::MessageDialog::warning(View,Title,QObject::tr("이름을 변경하지 못했습니다. 작업 기록을 확인하세요."));
            return;
        }
        QHash<QString,QString> Renamed;
        for (const auto& R : Plan) Renamed.insert(QDir::cleanPath(R.source_.path_),QDir::cleanPath(R.target_));
        View->Renamed(Renamed);
        emit View->reloadRequested(true);
        View->RefreshForm();
    }
}
