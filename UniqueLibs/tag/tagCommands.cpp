#include "stdafx.h"
#include "tagCommands.hpp"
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
#include "quickTagPopup.hpp"
#include "tagDetailView.hpp"
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
#include <QClipboard>
#include <QMimeData>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagCommands, "hc.tag.tagCommands")

namespace hc::tag
{
    namespace {
        const QString Mime=QStringLiteral("application/x-hc-tags-v1+json");

        TagView* editor(CmpPanel* Panel)
        {
            if (const auto* Detail=Panel->TagDetail()) return Detail->Source();
            return Panel->TagEditor();
        }

        CGridView* fileGrid(CmpPanel* Panel)
        {
            return Panel->CurrentTabIndex()<0 ? nullptr :
                qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        }

        void transfer(TagView* View,const QString& Id)
        {
            const auto Rows=View->Targets(Kind::All,Id=="hc.tag.extractArt" ? QStringLiteral("tag.artwork") : QString());
            const int Excluded=int(View->Selected().size()-Rows.size());
            if (Rows.isEmpty()) return;
            auto* Model=View->Model();
            auto* Wait=new QTimer(View);
            Wait->setSingleShot(true);
            Wait->setInterval(15000);
            QObject::connect(Model,&QAbstractItemModel::modelAboutToBeReset,Wait,[Wait]{Wait->stop(); Wait->deleteLater();});
            auto Finish=[View,Id,Rows,Model,Wait,Excluded] {
                if (!Wait->isActive()) return;
                if (Rows!=View->Targets(Kind::All,Id=="hc.tag.extractArt" ? QStringLiteral("tag.artwork") : QString())) { Wait->stop(); Wait->deleteLater(); return; }
                const auto& First=Model->Row(Rows.front());
                for (int I : Rows) if (!Model->Row(I).detailed_) return;
                if (Id=="hc.tag.extractArt" && Supports(First.path_,"tag.artwork") &&
                    First.original_.state_==meta::ReadState::Hit && !First.artworkLoaded_) return;
                Wait->stop();
                Wait->deleteLater();
                if (Id=="hc.tag.extractArt") {
                    if (!First.Value("tag.artwork").isEmpty()) View->ExtractArt();
                    else hc::ui::MessageDialog::information(View,QObject::tr("아트워크"),QObject::tr("추출할 그림이 없습니다."));
                    return;
                }
                auto* Clipboard=QGuiApplication::clipboard();
                if (Id=="hc.tag.copy") {
                    FieldMap Fields;
                    for (const auto& Key : FormKeys(First.kind_,true)) {
                        const auto Items=First.Value(Key);
                        if (Items.isEmpty() || !ValidValues(Key,Items)) continue;
                        bool Same=true;
                        for (int I : Rows) Same&=Model->Row(I).Value(Key)==Items;
                        if (Same) Fields.insert(Key,Items);
                    }
                    if (Fields.isEmpty()) {
                        hc::ui::MessageDialog::information(View,QObject::tr("태그 복사"),QObject::tr("복사할 공통 값이 없습니다."));
                        return;
                    }
                    auto* Data=new QMimeData;
                    Data->setData(Mime,QJsonDocument(EncodeFields(Fields)).toJson(QJsonDocument::Compact));
                    Clipboard->setMimeData(Data);
                    View->Report(QObject::tr("태그 복사 · %1개 파일 · %2개 제외").arg(Rows.size()).arg(Excluded),Excluded>0);
                    return;
                }
                const auto* Data=Clipboard->mimeData();
                if (!Data) return;
                const auto Bytes=Data->data(Mime);
                if (Bytes.size()>4*1024*1024) return;
                const auto Fields=DecodeFields(QJsonDocument::fromJson(Bytes).object());
                if (!Fields || Fields->isEmpty() || Fields->contains("tag.artwork")) return;
                QStringList Labels;
                for (auto It=Fields->cbegin();It!=Fields->cend();++It) {
                    if (It.value().isEmpty()) return;
                    Labels.append(Caption(It.key())+"  "+FieldText(It.key(),It.value()).left(90));
                }
                QMap<int,FieldMap> Changes;
                for (int I : Rows) {
                    const auto& R=Model->Row(I);
                    if (R.original_.state_!=meta::ReadState::Hit || R.original_.truncated_) continue;
                    for (auto It=Fields->cbegin();It!=Fields->cend();++It)
                        if (Supports(R.path_,It.key()) && ValidValues(It.key(),It.value())) Changes[I].insert(It.key(),It.value());
                }
                const int Skipped=Excluded+int(Rows.size()-Changes.size());
                if (Changes.isEmpty()) { View->Report(QObject::tr("태그 붙여넣기 · 0개 파일 · %1개 제외").arg(Skipped),Skipped>0); return; }
                hc::ui::MessageDialog Confirm(QMessageBox::Question,QObject::tr("태그 붙여넣기"),
                    QObject::tr("%1개 파일에 다음 값을 적용할까요? %2개 제외 · 저장 전까지 되돌릴 수 있습니다.").arg(Changes.size()).arg(Skipped),
                    QMessageBox::Ok|QMessageBox::Cancel,View);
                Confirm.setTextFormat(Qt::PlainText);
                Confirm.setDetailedText(Labels.join('\n'));
                if (Confirm.exec()!=QMessageBox::Ok || Rows!=View->Targets()) return;
                int Applied=0;
                for (auto It=Changes.cbegin();It!=Changes.cend();++It)
                    if (Model->Apply({It.key()},It.value())) ++Applied;
                View->Report(QObject::tr("태그 붙여넣기 · %1개 파일 적용 · %2개 제외").arg(Applied).arg(Excluded+Rows.size()-Applied),Excluded+Rows.size()>Applied);
                View->RefreshForm();
            };
            QObject::connect(Wait,&QTimer::timeout,Wait,&QObject::deleteLater);
            QObject::connect(View,&TagView::closed,Wait,&QObject::deleteLater);
            QObject::connect(View,&TagView::selectionChanged,Wait,Finish,Qt::QueuedConnection);
            Wait->start();
            Finish();
        }
    }

    bool CanInvoke(CmpPanel* Panel,const QString& Id)
    {
        if (!Panel) return false;
        auto* View=editor(Panel);
        if (View && !View->isEnabled()) return false;
        if (Id=="hc.tag.revert" || Id=="hc.tag.save") return View && View->Dirty();
        if (Id=="hc.tag.detail") return View;
        if (Id=="hc.tag.lookup" || Id=="hc.tag.workInfo") {
            return View && !View->Targets(Id=="hc.tag.lookup" ? Kind::Audio : Kind::Video).isEmpty();
        }
        if (View && Id=="hc.tag.extractArt") return !View->Targets(Kind::All,"tag.artwork").isEmpty();
        if (View && (Id=="hc.tag.copy" || Id=="hc.tag.paste") && View->Targets().isEmpty()) return false;
        if (Id=="hc.tag.quickEdit") return !View && fileGrid(Panel);
        if (Id=="hc.tag.paste") {
            const auto* Data=QGuiApplication::clipboard()->mimeData();
            if (!Data || !Data->hasFormat(Mime)) return false;
        }
        return View || fileGrid(Panel);
    }

    void Invoke(CmpPanel* Panel,const QString& Id,const QModelIndex& Cursor)
    {
        if (!TagView::Enabled() || !CanInvoke(Panel,Id)) return;
        auto* View=editor(Panel);
        if (Id=="hc.tag.organize") {
            if (auto* Command=Panel->window()->findChild<QAction*>("hc.automation.organize")) {
                const auto* Set=CPanelSet::Owner(Panel);
                CmpPanel* Other=Set ? Set->Target(Panel) : nullptr;
                Command->setProperty("source",Panel->CurrentPath());
                Command->setProperty("destination",Other ? Other->CurrentPath() : QString{});
                Command->setProperty("other",QVariant::fromValue(static_cast<QObject*>(Other)));
                Command->trigger();
            }
            return;
        }
        if (Id=="hc.tag.save") { View->Save(); return; }
        if (Id=="hc.tag.revert") { View->Revert(); return; }
        if (Id=="hc.tag.lookup" || Id=="hc.tag.workInfo") {
            if (!View->Detail()) emit View->detailRequested(true);
            emit View->lookupRequested(Id=="hc.tag.workInfo");
            return;
        }
        if (Id=="hc.tag.detail") { emit View->detailRequested(!View->Detail()); return; }
        if (Id=="hc.tag.quickEdit") {
            auto* Grid=fileGrid(Panel);
            const auto Index=Cursor.isValid() ? Cursor : Grid->CursorIndexForMenu();
            const auto Paths=Grid->ShellMenuPaths(Index);
            if (Paths.isEmpty()) return;
            for (const auto& Path : Paths) if (MediaKind(Path)==Kind::Other || !QFileInfo(Path).isFile()) {
                hc::ui::MessageDialog::information(Grid,QObject::tr("빠른 태그 편집"),QObject::tr("지원하는 미디어 파일을 선택하세요."));
                return;
            }
            (new QuickTagPopup(Panel,Grid,Index,Paths))->show();
            return;
        }
        if (!View) {
            const auto Paths=fileGrid(Panel)->ShellMenuPaths(Cursor);
            View=Panel->ShowTagView();
            if (View && !Paths.isEmpty()) View->Select(Paths);
            if (!View || Id=="hc.tag.view") return;
            QSet<QString> Actual;
            for (int I : View->Selected()) Actual.insert(QDir::cleanPath(View->Model()->Row(I).path_));
            if (Paths.size()!=Actual.size()) return;
            for (const auto& Path : Paths) if (!Actual.contains(QDir::cleanPath(Path))) return;
        }
        if (Id=="hc.tag.view") View->EnsureKeyboardFocusOnView();
        else transfer(View,Id);
    }
}
