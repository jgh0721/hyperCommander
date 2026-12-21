#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "../saveFrame.hpp"
#include "core/searchText.hpp"

/// 공통 라이브러리
#include "commonLibs/index/queryKeys.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QListWidget>
#include <QShortcut>
#include <QUuid>

namespace hc::search
{
    using namespace settingsUi;

    namespace
    {
        class GroupEditor final : public QDialog
        {
        public:
            GroupEditor(QWidget* Parent,Facets Groups,const QJsonArray& Volumes,QString Mono)
                : QDialog(Parent,Qt::Dialog | Qt::FramelessWindowHint), groups_(std::move(Groups)), mono_(std::move(Mono))
            {
                setObjectName("groupEditor");
                setWindowTitle(tr("필터 묶음 편집"));
                setFixedSize(920,728);
                SaveHeader(this,920,fm::ui::glyph::Funnel,tr("필터 창에 보일 묶음과 항목, 항목마다 붙는 조건 구문을 정합니다."));
                for (const auto& V : Volumes) {
                    const auto Root = QDir::toNativeSeparators(V.toObject()["root"].toString());
                    volumes_.append({Root,Root,Root});
                }
                auto* Left = Card(this,"groupOrder",tr("묶음"),{17,97,300,550});
                Label(Left,tr("위에서부터 필터 창에 보입니다 · 끌어서 순서 변경"),{17,57,266,32},12,T::Fg3);
                order_ = new QListWidget(Left);
                order_->setObjectName("groupList");
                order_->setGeometry(17,97,266,162);
                order_->setFont(face(this,14));
                order_->setDragDropMode(QAbstractItemView::InternalMove);
                order_->setDefaultDropAction(Qt::MoveAction);
                order_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                Label(Left,tr("미디어 태그는 묶음으로 두지 않습니다 — 검색어에 artist: · year: · tag.photo.camera: 처럼 씁니다(결정 8)."),
                    {17,267,266,48},12,T::Fg3);
                const auto Action = [this,Left](QString Id,QString Text,int X,int Width,auto Fn) {
                    auto* B = Button(Left,Id,Text,{X,9,Width,24});
                    connect(B,&QToolButton::clicked,this,Fn);
                };
                Action("addGroup",tr("추가"),77,42,[this]{ add(false); });
                Action("copyGroup",tr("복제"),127,42,[this]{ add(true); });
                Action("removeGroup",tr("삭제"),177,42,[this] {
                    const int Row = order_->currentRow();
                    if (Row<0) return;
                    groups_.removeAt(Row);
                    reload(Row);
                });
                Action("groupUp","↑",227,24,[this]{ moveGroup(-1); });
                Action("groupDown","↓",259,24,[this]{ moveGroup(1); });

                right_ = Card(this,"groupDetail",{},{333,97,570,550},26);
                Field(right_,43,tr("이름(N)"));
                name_ = new QLineEdit(right_);
                name_->setGeometry(193,43,260,32);
                name_->setObjectName("groupName");
                auto* Focus = new QShortcut(QKeySequence("Alt+N"),this);
                connect(Focus,&QShortcut::activated,this,[this]{ name_->setFocus(); name_->selectAll(); });
                Field(right_,83,tr("조건 키"));
                QList<QPair<QString,QString>> Keys;
                for (const auto& Key : index::QueryKeys) {
                    if (Key.key_==index::QueryKey::Tag) continue;
                    const QString Id(Key.name_);
                    Keys.append({Id,Id+":"});
                }
                key_ = Combo(right_,"groupKey",{193,83,260,32},Keys,"ext");
                Field(right_,123,tr("고르는 방법"));
                multi_ = Segments(right_,"multi",{193,123,360,32},{tr("여러 개 (또는)"),tr("하나만")},0,129);
                Label(right_,tr("항목"),{17,171,180,24})->setFont(face(this,15,true));
                const auto Item = [this](QString Id,QString Text,int X,int Width,auto Fn) {
                    auto* B = Button(right_,Id,Text,{X,171,Width,24});
                    connect(B,&QToolButton::clicked,this,Fn);
                };
                Item("addItem",tr("추가"),397,42,[this] {
                    auto& Values = group().options_;
                    QStringList Used;
                    for (const auto& O : Values) Used << O.label_;
                    Values.append({id(),unique(tr("새 항목"),Used),{}});
                    fillItems(Values.size()-1);
                    table_->editItem(table_->item(Values.size()-1,2));
                });
                Item("removeItem",tr("삭제"),447,42,[this]{
                    const int Row = table_->currentRow();
                    if (Row>=0) group().options_.removeAt(Row);
                    fillItems(Row);
                });
                Item("itemUp","↑",497,24,[this]{ moveItem(-1); });
                Item("itemDown","↓",529,24,[this]{ moveItem(1); });
                table_ = Table(right_,"groupItems",{17,203,536,290},{tr("보이기"),tr("이름"),tr("조건")},{67,150,317});
                Label(right_,tr("같은 묶음 안은 ‘또는’, 묶음끼리는 ‘그리고’ 로 합칩니다. 칩 말풍선과 상태 표시줄에는 이 조건 구문이 그대로 보입니다."),
                    {17,501,536,32},12,T::Fg3);
                status_ = Label(this,{},{17,681,580,30},12,T::Fg2);
                status_->setObjectName("groupStatus");
                auto* Reset = Button(this,"reset",tr("기본값으로"),{611,680,109,32});
                auto* Cancel = Button(this,"groupCancel",tr("취소(C)"),{728,680,83,32});
                ok_ = Button(this,"groupOk",tr("확인(O)"),{818,680,85,32},BarButton::Primary);
                ok_->setShortcut(QKeySequence("Alt+O"));
                Cancel->setShortcut(QKeySequence("Alt+C"));
                connect(Reset,&QAbstractButton::clicked,this,[this]{ groups_=DefaultFacets(); reload(1); });
                connect(Cancel,&QAbstractButton::clicked,this,&QDialog::reject);
                connect(ok_,&QAbstractButton::clicked,this,&QDialog::accept);
                connect(order_,&QListWidget::currentRowChanged,this,[this](int){ if (!loading_) select(); });
                connect(order_,&QListWidget::itemChanged,this,[this](QListWidgetItem* Item) {
                    if (!loading_) groups_[order_->row(Item)].enabled_ = Item->checkState()==Qt::Checked;
                });
                connect(order_->model(),&QAbstractItemModel::rowsAboutToBeMoved,this,[this]{ loading_ = true; });
                connect(order_->model(),&QAbstractItemModel::rowsMoved,this,[this](QModelIndex,int From,int,QModelIndex,int To){
                    if (To>From) --To;
                    groups_.move(From,To);
                    loading_ = false;
                    order_->setCurrentRow(To);
                    select();
                });
                connect(name_,&QLineEdit::textEdited,this,[this](QString Text) {
                    group().title_ = group().chip_ = Text.trimmed();
                    caption();
                    validate();
                });
                connect(key_,&QComboBox::currentIndexChanged,this,[this]{
                    if (loading_) return;
                    group().key_ = key_->currentData().toString();
                    caption();
                });
                connect(multi_,&QButtonGroup::idClicked,this,[this](int Value){ group().multi_ = Value==0; });
                connect(table_,&QTableWidget::currentCellChanged,this,[this]{ if (!loading_) enableActions(); });
                connect(table_,&QTableWidget::cellChanged,this,[this](int Row,int Column){
                    if (loading_ || Column==0 || group().id_=="vol") return;
                    auto& Option = group().options_[Row];
                    auto* Cell = table_->item(Row,Column);
                    auto& Value = Column==1 ? Option.label_ : Option.expression_;
                    Value = Cell->text().trimmed();
                    const QSignalBlocker Guard(table_);
                    Cell->setToolTip(Value);
                    validate();
                });
                reload(1);
                name_->setFocus();
            }

            Facets groups_;
        protected:
            void paintEvent(QPaintEvent*) override
            {
                QPainter P(this);
                PaintSaveFrame(P,this,themeColorsFor(this));
            }

        private:
            FacetGroup& group() { return groups_[order_->currentRow()]; }
            static QString id() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
            static QString unique(QString Base,const QStringList& Used)
            {
                auto Name = Base;
                for (int N=2;Used.contains(Name,Qt::CaseInsensitive);++N) Name = Base+" "+QString::number(N);
                return Name;
            }

            void add(bool Copy)
            {
                QStringList Used;
                for (const auto& G : std::as_const(groups_)) Used << G.title_;
                FacetGroup Next = Copy ? group() : FacetGroup{};
                const auto Name = unique(Copy ? tr("%1 복사본").arg(Next.title_) : tr("새 묶음"),Used);
                Next.id_ = id();
                Next.title_ = Next.chip_ = Name;
                if (!Copy) Next.key_ = "ext";
                groups_.append(Next);
                reload(groups_.size()-1);
                name_->setFocus();
                name_->selectAll();
            }

            void moveGroup(int Offset)
            {
                const int Row = order_->currentRow();
                groups_.move(Row,Row+Offset);
                reload(Row+Offset);
            }

            void moveItem(int Offset)
            {
                const int Row = table_->currentRow();
                group().options_.move(Row,Row+Offset);
                fillItems(Row+Offset);
            }

            void reload(int Row)
            {
                loading_ = true;
                order_->clear();
                for (const auto& G : std::as_const(groups_)) {
                    auto* Item = new QListWidgetItem(G.title_,order_);
                    Item->setSizeHint({240,32});
                    Item->setToolTip(G.title_+" "+G.key_+":");
                    Item->setCheckState(G.enabled_ ? Qt::Checked : Qt::Unchecked);
                    Item->setFlags(Item->flags() & ~Qt::ItemIsDropEnabled);
                    auto* Key = Label(order_,G.key_+":",{0,0,70,32},12,T::Fg3);
                    Key->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                    Key->setContentsMargins(0,0,14,0);
                    order_->setItemWidget(Item,Key);
                }
                order_->setCurrentRow(std::min(Row,int(groups_.size())-1));
                loading_ = false;
                select();
            }

            void caption()
            {
                const auto& G = group();
                auto* Item = order_->currentItem();
                Item->setText(G.title_);
                Item->setToolTip(G.title_+" "+G.key_+":");
                if (auto* K = qobject_cast<QLabel*>(order_->itemWidget(Item))) K->setText(G.key_+":");
                auto* Title = right_->findChild<QLabel*>("groupDetail.title");
                const auto Text = tr("선택한 묶음 — %1").arg(G.title_);
                Title->setText(Title->fontMetrics().elidedText(Text,Qt::ElideRight,526));
                right_->setToolTip(Text);
            }

            void select()
            {
                const int Row = order_->currentRow();
                const QScopedValueRollback Guard(loading_,true);
                right_->setEnabled(Row>=0);
                const bool Fixed = Row<0 || group().id_=="vol";
                findChild<QWidget*>("copyGroup")->setEnabled(!Fixed);
                findChild<QWidget*>("removeGroup")->setEnabled(!Fixed);
                findChild<QWidget*>("groupUp")->setEnabled(Row>0);
                findChild<QWidget*>("groupDown")->setEnabled(Row>=0 && Row+1<groups_.size());
                if (Row<0) { validate(); return; }
                caption();
                name_->setText(group().title_);
                key_->setCurrentIndex(key_->findData(group().key_));
                key_->setEnabled(!Fixed);
                multi_->button(group().multi_ ? 0 : 1)->setChecked(true);
                right_->findChild<QWidget*>("multi")->setEnabled(!Fixed);
                fillItems(1);
            }

            void fillItems(int Selection)
            {
                const QScopedValueRollback Guard(loading_,true);
                const bool Fixed = group().id_=="vol";
                const auto& Options = Fixed ? volumes_ : group().options_;
                table_->setRowCount(0);
                table_->setRowCount(Options.size());
                table_->setEditTriggers(Fixed ? QAbstractItemView::NoEditTriggers :
                    QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
                for (int Row=0;Row<Options.size();++Row) {
                    const auto& O = Options[Row];
                    auto* Box = Tick(table_,Row,!Fixed,O.enabled_,"groupTick"+QString::number(Row));
                    Box->setAccessibleName(O.label_);
                    connect(Box,&QCheckBox::clicked,this,[this,Row](bool On){ group().options_[Row].enabled_ = On; });
                    table_->item(Row,0)->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                    Cell(table_,Row,1,O.label_);
                    Cell(table_,Row,2,O.expression_);
                    auto Font = face(table_,12);
                    Font.setFamily(mono_);
                    table_->item(Row,2)->setFont(Font);
                }
                if (!Options.isEmpty()) table_->setCurrentCell(std::clamp(Selection,0,int(Options.size())-1),1);
                enableActions();
                validate();
            }

            void enableActions()
            {
                const bool Editable = order_->currentRow()>=0 && group().id_!="vol";
                const int Row = table_->currentRow();
                findChild<QWidget*>("addItem")->setEnabled(Editable);
                findChild<QWidget*>("removeItem")->setEnabled(Editable && Row>=0);
                findChild<QWidget*>("itemUp")->setEnabled(Editable && Row>0);
                findChild<QWidget*>("itemDown")->setEnabled(Editable && Row>=0 && Row+1<table_->rowCount());
            }

            void validate()
            {
                const QSignalBlocker Guard(table_);
                QString Error;
                QSet<QString> Names;
                for (int I=0;I<groups_.size();++I) {
                    const auto& G = groups_[I];
                    const bool Current = I==order_->currentRow();
                    const auto Key = G.title_.toCaseFolded();
                    const bool BadName = Key.isEmpty() || Names.contains(Key);
                    if (Current) fm::style::setInvalid(name_,BadName);
                    if (BadName) Error = text::BadName;
                    Names.insert(Key);
                    QSet<QString> Items;
                    for (int J=0;J<G.options_.size();++J) {
                        const auto& O = G.options_[J];
                        const auto Label = O.label_.toCaseFolded();
                        const auto Q = ParseQuery(O.expression_);
                        const bool Invalid = !Q.Valid() || Q.Media() || Q.content_ || Q.expression_.isEmpty();
                        const bool Duplicate = Label.isEmpty() || Items.contains(Label);
                        if (Duplicate) Error = text::BadName;
                        else if (Invalid && Error.isEmpty()) Error = tr("필터에 쓸 수 있는 조건을 입력하세요.");
                        Items.insert(Label);
                        if (Current && G.id_!="vol") {
                            table_->item(J,1)->setData(Qt::UserRole,int(Duplicate ? T::Danger : T::Fg));
                            table_->item(J,2)->setData(Qt::UserRole,int(Invalid ? T::Danger : T::Fg));
                        }
                    }
                }
                ok_->setEnabled(Error.isEmpty());
                auto Palette = status_->palette();
                Palette.setColor(QPalette::WindowText,themeColorsFor(this)[Error.isEmpty() ? T::Fg2 : T::Danger]);
                status_->setPalette(Palette);
                status_->setText(Error.isEmpty() ? tr("묶음 %1개 · 확인으로 저장 · 취소로 이전 내용 유지").arg(groups_.size()) : Error);
            }

            QListWidget* order_;
            QWidget* right_;
            QLineEdit* name_;
            QComboBox* key_;
            QButtonGroup* multi_;
            QTableWidget* table_;
            QLabel* status_;
            QAbstractButton* ok_;
            QString mono_;
            QList<FacetOption> volumes_;
            bool loading_ = false;
        };
    }

    void SettingsDialog::editGroups()
    {
        auto* Dialog = new GroupEditor(this,draft_.facets_,services_.volumes_,page("font")["mono"].toObject()["family"].toString());
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(Dialog,&QDialog::accepted,this,[this,Dialog] {
            draft_.facets_ = Dialog->groups_;
            updateFacets();
        });
        Dialog->open();
        Dialog->move(mapToGlobal(QPoint(140,32)));
    }
}
