#include "stdafx.h"
#include "planPreview.hpp"

/// 모듈
#include "UniqueLibs/areaFontBinding.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <fmwidgets/DialogWidgets.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcplanPreview,"hc.rule")

namespace hc::rules
{
    namespace {
        class BadgeDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint(QPainter* Painter,const QStyleOptionViewItem& Option,const QModelIndex& Index) const override
            {
                const auto Text=Index.data().toString();
                if (Text.isEmpty()) return;
                const auto Type=Index.data(Qt::UserRole).toInt();
                using Tone=fm::style::Tone;
                const auto Role=Type==5 || Type>=8 ? Tone::Danger : Type==1 ? Tone::Info : Tone::Mute;
                const auto& Colors=fm::style::ThemeManager::instance().colors();
                const auto Box=QStyle::alignedRect(Qt::LeftToRight,Qt::AlignCenter,
                    QSize(qMin(Option.rect.width()-4,QFontMetrics(fm::style::pixelFont(QFont(),11.5,QFont::DemiBold)).horizontalAdvance(Text)+19),20),Option.rect);
                Painter->save();
                Painter->setRenderHint(QPainter::Antialiasing);
                fm::style::paintTag(Painter,Box,Text,Role,Colors,true);
                if (Type==2 || Type==7 || Type==5) {
                    Painter->setPen(Qt::NoPen);
                    Painter->setBrush(Type==2?QColor("#7047bc"):Type==5?QColor("#bb451d"):QColor("#e2e4e9"));
                    Painter->drawRoundedRect(Box,10,10);
                    Painter->setPen(Type==7?QColor("#454955"):QColor(Qt::white));
                    Painter->setFont(fm::style::pixelFont(QFont(),11.5,QFont::DemiBold));
                    Painter->drawText(Box,Qt::AlignCenter,Text);
                }
                Painter->restore();
            }
        };
    }

    PlanPreview::PlanPreview(QWidget* Parent) : QWidget(Parent)
    {
        auto* Layout=new QVBoxLayout(this);
        Layout->setContentsMargins(0,4,0,0);
        filters_=new QHBoxLayout;
        Layout->addLayout(filters_);
        bar_=new QWidget;
        bar_->setFixedHeight(4);
        auto* Bar=new QHBoxLayout(bar_);
        Bar->setContentsMargins(0,0,0,0);
        Bar->setSpacing(0);
        Layout->addWidget(bar_);
        grid_=new QTableWidget(0,5);
        grid_->setObjectName("hc.rule.preview");
        grid_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        grid_->setSelectionBehavior(QAbstractItemView::SelectRows);
        grid_->setHorizontalHeaderLabels({tr("결과"),tr("원본"),tr("→ 대상"),tr("규칙"),tr("메모")});
        grid_->verticalHeader()->hide();
        grid_->setShowGrid(false);
        grid_->setTextElideMode(Qt::ElideMiddle);
        grid_->setWordWrap(false);
        if (auto* Window=Parent->window()->parentWidget())
            for (auto* W : Window->window()->findChildren<QWidget*>())
                if (W->inherits("Qtitan::Grid")) { grid_->setFont(W->font()); break; }
        grid_->verticalHeader()->setMinimumSectionSize(22);
        grid_->verticalHeader()->setDefaultSectionSize(qMax(24,grid_->fontMetrics().height()+3));
        grid_->setItemDelegateForColumn(0,new BadgeDelegate(grid_));
        grid_->setColumnWidth(0,94);
        grid_->setColumnWidth(3,72);
        grid_->setColumnWidth(4,qMax(145,grid_->fontMetrics().horizontalAdvance(tr("같은 이름 → 번호 붙임"))+15));
        for (int I : {1,2}) grid_->horizontalHeader()->setSectionResizeMode(I,QHeaderView::Stretch);
        Layout->addWidget(grid_);
        Show(nullptr);
    }

    QStringList PlanPreview::Show(const Plan* Work,const Report* Result)
    {
        const QStringList Names{tr("전체"),tr("이동"),tr("이동·이름"),tr("복사"),tr("이름"),tr("충돌"),tr("건너뜀"),tr("변경 없음"),tr("확인 대기"),tr("범위 밖"),tr("태그")};
        const QStringList Colors{"#657281","#2566ab","#7047bc","#217450","#67549c","#bb451d","#777b83","#b4bbc5","#ac3740","#bd4320","#156d74"};
        QList<int> Counts(Names.size(),0), Types;
        QStringList Targets;
        grid_->setUpdatesEnabled(false);
        grid_->clearContents();
        const auto Rows=Work ? Work->Items() : QList<Item>{};
        grid_->setRowCount(int(Rows.size()));
        QHash<int,Outcome> Outcomes;
        if (Result) for (const auto& O : Result->rows_) Outcomes.insert(O.index_,O);
        for (int I=0; I<Rows.size(); ++I) {
            const auto& E=Rows[I];
            const auto O=Outcomes.value(I);
            const bool Rename=QFileInfo(E.source_.path_).fileName()!=QFileInfo(E.target_).fileName();
            auto Type=E.action_=="move"?(Rename?2:1):E.action_=="copy"?3:E.action_=="rename"?4:E.action_=="setTags"?10:
                E.note_=="unchanged"?7:6;
            if ((E.existing_ || E.numbered_) && !Result) Type=5;
            if (Result && !O.completed_ && O.reason_!="rule-skip") Type=8;
            if (E.outside_) Type=9;
            if (E.companion_) Type=Types[E.group_];
            else { ++Counts[0]; ++Counts[Type]; }
            Types.append(Type);
            if (!E.target_.isEmpty()) Targets.append(E.target_);
            const auto Prefix=E.companion_ ? QStringLiteral("  ↳ ") : QString{};
            const auto& Spec=Work->Spec();
            const auto Relative=E.source_.path_.isEmpty()?QString{}:QDir(Spec.SourceFor(E.source_.path_)).relativeFilePath(E.source_.path_);
            const auto Route=E.rule_>0 && E.rule_<=Spec.routes_.size()?Spec.routes_[E.rule_-1].toObject():QJsonObject{};
            const QStringList Cells{E.companion_ ? QString{} : Names[Type],Prefix+QDir::toNativeSeparators(Relative),
                E.target_.isEmpty() ? QStringLiteral("—") : Prefix+QDir::toNativeSeparators(E.target_),
                E.companion_ ? tr("딸림") : E.note_=="unchanged"?QStringLiteral("—"):Route["title"].toString().section(" — ",0,0),
                Result ? (O.completed_ ? tr("완료") : O.reason_=="rule-skip" ? tr("건너뜀") : O.reason_) :
                    E.outside_?tr("허용 동작과 충돌 정책 확인"):E.numbered_?tr("같은 이름 → 번호 붙임"):E.existing_?tr("같은 이름이 있음"):
                    E.note_=="missing" ? (Route["kind"]=="image"?tr("촬영 일시 없음"):tr("태그 부족")) :
                    E.note_=="unchanged" ? tr("일치 없음") : E.note_=="skip"?tr("규칙에서 건너뜀"):E.note_};
            for (int J=0;J<Cells.size();++J) {
                auto* Cell=new QTableWidgetItem(Cells[J]);
                Cell->setToolTip(J==1?QDir::toNativeSeparators(E.source_.path_):Cells[J]);
                if (!J) Cell->setData(Qt::UserRole,Type);
                grid_->setItem(I,J,Cell);
            }
            grid_->showRow(I);
        }
        grid_->setUpdatesEnabled(true);
        for (auto* Layout : {filters_,static_cast<QHBoxLayout*>(bar_->layout())})
            while (auto* Child=Layout->takeAt(0)) { delete Child->widget(); delete Child; }
        auto* Group=new QButtonGroup(bar_);
        for (int I=0;I<Counts.size();++I) {
            if (I && !Counts[I] && I!=1 && I!=2 && I!=5 && I!=6 && I!=7) continue;
            auto* B=new fm::ui::ChipButton(Names[I]+" "+QString::number(Counts[I]));
            B->setGlyph(fm::ui::glyph::None);
            B->setFilterStyle(true);
            B->setAutoDefault(false);
            if (I) {
                QPixmap Dot(10,10);
                Dot.fill(Qt::transparent);
                QPainter P(&Dot);
                P.setRenderHint(QPainter::Antialiasing);
                P.setPen(Qt::NoPen);
                P.setBrush(QColor(Colors[I]));
                P.drawEllipse(QRectF(1,1,8,8));
                P.end();
                B->setIcon(QIcon(Dot));
            }
            B->setCheckable(true);
            B->setChecked(!I);
            Group->addButton(B,I);
            filters_->addWidget(B);
            if (I && Counts[I]) {
                auto* Segment=new QWidget;
                Segment->setStyleSheet("background:"+Colors[I]);
                static_cast<QHBoxLayout*>(bar_->layout())->addWidget(Segment,Counts[I]);
            } else if (!I) connect(B,&QObject::destroyed,Group,&QObject::deleteLater);
        }
        filters_->addStretch();
        connect(Group,&QButtonGroup::idClicked,this,[this,Types](int Selected){
            for (int I=0;I<Types.size();++I) grid_->setRowHidden(I,Selected && Selected!=Types[I]);
        });
        return Targets;
    }

    QJsonArray History(const QString& Config,int Days)
    {
        QJsonArray Out;
        if (Config.isEmpty()) return Out;
        QDir Dir(Config+"/meta/runs");
        const auto Since=QDateTime::currentDateTimeUtc().addDays(Days==7 || Days==90 ? -Days : -30);
        for (const auto& F : Dir.entryInfoList({"*.json"},QDir::Files|QDir::NoSymLinks,QDir::Time)) {
            if (QUuid(F.baseName()).isNull()) continue;
            QFile File(F.absoluteFilePath());
            if (!File.open(QIODevice::ReadOnly)) continue;
            auto J=QJsonDocument::fromJson(File.read(65536)).object();
            if (J["run"].toString()!=F.baseName() || J["version"]!=1) continue;
            if (F.lastModified()<Since) { File.close(); File.remove(); continue; }
            Out.append(J);
        }
        return Out;
    }

    bool RecordRun(const QString& Config,const QString& Name,const QString& Actor,const Report& Result,bool Undo)
    {
        if (Config.isEmpty() || QUuid(Result.run_).isNull() || !QDir().mkpath(Config+"/meta/runs")) return false;
        int Done=0,Skip=0;
        QJsonArray Held;
        for (const auto& O : Result.rows_) {
            if (O.completed_) ++Done;
            else if (O.reason_=="rule-skip") ++Skip;
            else if (Held.size()<256) Held.append(QJsonObject{{"row",O.index_},{"reason",O.reason_}});
        }
        const auto Count=Result.rows_.size()-Done-Skip+int(Result.cancelled_ || !Result.error_.isEmpty());
        // Undo uses the original journal ID. Give the history event its own
        // key so that it never replaces the reviewed run or its held items.
        const auto Id=Undo ? QUuid::createUuid().toString(QUuid::WithoutBraces) : Result.run_;
        QJsonObject Data{{"version",1},{"run",Id},{"name",Name},{"actor",Actor},{"undo",Undo},
            {"time",QDateTime::currentDateTimeUtc().toSecsSinceEpoch()},{"done",Done},{"skip",Skip},
            {"held",Count},{"issues",Held},{"error",Result.error_},{"cancelled",Result.cancelled_}};
        if (Undo) Data["undoOf"]=Result.run_;
        QSaveFile File(Config+"/meta/runs/"+Id+".json");
        const auto Bytes=QJsonDocument(Data).toJson(QJsonDocument::Compact);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes)==Bytes.size() && File.commit();
    }
}
