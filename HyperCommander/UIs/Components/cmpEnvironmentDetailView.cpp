#include "stdafx.h"
#include "cmpEnvironmentDetailView.hpp"
#include "detailParts.hpp"
#include "HyperCommander/UIs/registryDraftNotice.hpp"
#include "HyperCommander/UIs/registryDetailLayout.hpp"
#include <QJsonDocument>

/// 모듈
/// UIs
#include "cmpEnvironmentView.hpp"
#include "HyperCommander/UIs/environmentEditors.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/registry/registryCatalog.hpp"
#include "UniqueLibs/system/environmentStorage.hpp"
#include "UniqueLibs/system/environmentPathProbe.hpp"
#include "commonLibs/system/environmentSensitivity.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmwidgets/Label.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/ScrollPanel.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QVBoxLayout>
#include <QLocale>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcEnvironmentDetailView, "hc.ui.environmentDetail")
using namespace hc::environment;
CEnvironmentDetailView::CEnvironmentDetailView(QWidget* Parent) : CViewT(Parent)
{
    viewMode_ = VM_DETAIL; setObjectName("hc.environment.detail");
    title_ = hc::ui::ValueDetailTitle( this ); title_->setText(tr("환경 변수"));
    useListBackground();
    recovery_ = new hc::ui::DraftNotice( this );
    auto* Layout = hc::ui::ValueDetailBody( this, hc::ui::DetailTitleRow( title_, this ), recovery_ );
    notice_ = new fm::ui::Label({}, fm::ui::Label::Help, this); notice_->setWordWrap(true); notice_->setContentsMargins( 16, 0, 16, 8 ); Layout->addWidget(notice_); notice_->hide();
    tabs_ = hc::ui::ValueDetailTabs( this ); tabs_->setObjectName("hc.environment.detailTabs"); Layout->addWidget(tabs_, 1);
    const auto TextPage = [this](const QString& Title, QLabel*& Text, QFormLayout** Form = nullptr) {
        auto* Scroll = new fm::ui::ScrollPanel(this); auto* Content = new QWidget; auto* Body = hc::ui::NewDetailPage(Content);
        Body->setContentsMargins( 16, 16, 16, 16 );
        Text = hc::ui::NewDetailText(Content); Body->addWidget(Text);
        if (Form) { *Form = hc::ui::NewDetailForm(); Body->addLayout(*Form); }
        Body->addStretch(1); Scroll->setContentWidget(Content); tabs_->addTab(Scroll, Title);
    };
    TextPage(tr("설명"), description_, &facts_);
    editor_ = new EnvironmentValueEditor(this);
    auto* Values = new fm::ui::ScrollPanel(tabs_); Values->setContentWidget(editor_); tabs_->addTab(Values, tr("값"));
    TextPage(tr("적용"), stages_); TextPage(tr("출처"), origin_);
    auto* Actions = new hc::ui::ValueDetailActions( this ); Layout->addWidget( Actions );
    edit_ = Actions->Add("hc.environment.detail.edit", tr("값 편집"), "F4");
    connect(edit_, &QPushButton::clicked, this, [this] { if (source_) emit source_->sigCommandRequested("hc.systemEnvironment.edit"); });
    auto* Follow = Actions->Add("hc.environment.detailFollow", tr("원본 따라가기"));
    connect(Follow, &QPushButton::clicked, this, &CEnvironmentDetailView::FollowRequested);
    connect(editor_, &EnvironmentValueEditor::SaveRequested, this, [this](const Value& Original, const Value& Draft) {
        if (!pending_ && !busy_) emit SaveRequested(Original, Draft);
    });
    const auto Changed = [this](bool) {
        if (pending_) return;
        const bool Modified = editor_->IsModified();
        if (!Modified && !modified_) return;
        modified_ = Modified;
        if (!Modified) recovery_->Clear();
        emit draftChanged();
    };
    connect(editor_, &EnvironmentValueEditor::ModifiedChanged, this, Changed);
    connect(editor_, &EnvironmentValueEditor::caretChanged, this, [this] { if (modified_ && !pending_) emit draftChanged(); });
    connect(editor_, &EnvironmentValueEditor::CancelRequested, this, &CEnvironmentDetailView::Update);
    connect(editor_, &EnvironmentValueEditor::ExpansionRequested, this, [this] { updateExpansion(); });
    connect(editor_, &EnvironmentValueEditor::ModifiedChanged, this, [this](bool Modified) { if (Modified) updateExpansion(); });
    tabs_->setCurrentIndex(0);
}
void CEnvironmentDetailView::SetSource(CEnvironmentView* Source)
{
    if (pending_ && source_ != Source) return;
    if (source_ == Source) { Update(); return; }
    if (busy_ || editor_->IsModified()) { notice_->setText(tr("현재 초안을 저장하거나 버린 뒤 다른 항목으로 이동하세요.")); notice_->show(); return; }
    if (source_) disconnect(source_, nullptr, this, nullptr);
    source_ = Source;
    if (source_) {
        connect(source_, &CEnvironmentView::sigCursorChanged, this, &CEnvironmentDetailView::Update);
        connect(source_, &QObject::destroyed, this, [this] { source_.clear(); notice_->setText(tr("원본 보기가 닫혔습니다. 초안을 저장할 수 없습니다.")); notice_->show(); editor_->SetBusy(true); });
    }
    Update();
}
CEnvironmentView* CEnvironmentDetailView::Source() const { return source_; }
void CEnvironmentDetailView::Update()
{
    if (pending_) return;
    if (!source_ || !source_->Session()) return;
    edit_->setEnabled(source_->CanExecuteCommand("hc.systemEnvironment.edit"));
    const auto* Row = source_->Current();
    if (!Row || !Row->value_) {
        if (busy_ || editor_->IsModified()) return;
        description_->clear(); hc::ui::ClearDetailRows(facts_); stages_->clear(); origin_->clear(); editor_->setEnabled(false); title_->setText(tr("환경 변수"));
        if (source_->Scope() == EnvironmentViewScope::History) if (const auto Record = source_->CurrentHistory()) {
            title_->setText(tr("변경 기록"));
            description_->setText(tr("상태: %1\n적용된 단계: %2 / %3\n오류 코드: %4").arg(Record->state).arg(Record->completed).arg(Record->plan.steps.size()).arg(Record->error));
            origin_->setText(Record->directory); stages_->setText(tr("작업 ID: %1\n원본 작업: %2").arg(Record->plan.id, Record->plan.parentId));
            if (const auto Step = source_->CurrentHistoryStep()) {
                const auto Raw = Step->after ? Step->after : Step->before;
                if (Raw) {
                    const auto Decoded = DecodeEnvironmentValue(*Raw, Step->location.hive == hc::registry::Hive::LocalMachine ? Scope::System : Scope::User);
                    if (Decoded) { editor_->SetValue(Decoded.value, true, Step->sensitive); editor_->setEnabled(true); }
                }
            }
        }
        return;
    }
    if (busy_ || editor_->IsModified()) {
        if (shownId_ != Row->id_) { notice_->setText(tr("초안을 유지하고 있습니다. 저장 또는 버리기를 먼저 선택하세요.")); notice_->show(); }
        return;
    }
    shownId_ = Row->id_; const auto Value = *Row->value_;
    const bool Writable = source_->Scope() == EnvironmentViewScope::User || source_->Scope() == EnvironmentViewScope::System;
    editor_->setEnabled(true);
    title_->setText(QString::fromStdWString(Value.name_));
    static const auto Catalog = hc::registry::BuiltinRegistryCatalog::Bundled();
    const auto Description = Catalog.Find(EnvironmentLocation(Value.scope_ == Scope::System ? Scope::System : Scope::User),
        QString::fromStdWString(Value.name_), quint32(Value.type_), QLocale().name().replace('_', '-'));
    QStringList Known;
    for (const auto& Option : Description.metadata["options"].toArray()) {
        if (Option.isString()) Known.append(Option.toString());
        else if (Option.isArray() && !Option.toArray().isEmpty()) Known.append(Option.toArray().first().toString());
        else if (Option.isObject()) Known.append(Option.toObject()["value"].toString());
    }
    editor_->SetValue(Value, !Writable, Row->masked_, Known, Description.metadata["environmentEditor"].toObject()["folder"].toBool());
    description_->setText(Description ? (Description.text.isEmpty() ? Description.title : Description.text)
        : tr("이 변수의 설명이 카탈로그에 없습니다. 사용하는 프로그램의 문서를 확인하세요."));
    const auto Where = EnvironmentLocation(Value.scope_ == Scope::System ? Scope::System : Scope::User);
    hc::ui::SetDetailRows(facts_, {{tr("형식"), Value.type_ == ValueType::ExpandString ? "REG_EXPAND_SZ" : "REG_SZ"}, {tr("지금 값"), Row->text_},
        {tr("점검"), Row->check_}, {tr("비교"), Row->comparison_}, {tr("위치"), Writable ? Where.Path() : source_->PathText()}, {tr("주의"), Description.warnings.join('\n')}});
    const auto& Snapshot = source_->Session()->Snapshot();
    QStringList Names; for (const auto& [Name, Effective] : Snapshot.merged_.values_) Names.append(QString::fromStdWString(Name)); editor_->SetVariableNames(Names);
    QStringList Lines;
    const auto Found = Snapshot.merged_.values_.find(Value.name_);
    if (Found != Snapshot.merged_.values_.end()) {
        for (const auto& Origin : Found->second.origins_) {
            const auto Display = Row->masked_ ? QStringLiteral("••••••••") : QString::fromStdWString(Origin.expanded_);
            Lines.append(tr("%1단계 · %2%3\n%4").arg(Origin.stage_).arg(Origin.value_.scope_ == Scope::System ? tr("시스템") : Origin.value_.scope_ == Scope::User ? tr("사용자") : tr("기본·계정")).arg(Origin.appended_ ? tr(" · 이어 붙임") : QString()).arg(Display));
            for (const auto& Ref : Origin.unresolved_) Lines.append(tr("확장되지 않은 참조: %1 (사유 %2)").arg(QString::fromStdWString(Ref.name_)).arg(int(Ref.issue_)));
        }
        Lines.append(tr("최종 적용 결과\n%1").arg(Row->masked_ ? QStringLiteral("••••••••") : QString::fromStdWString(Found->second.value_)));
    }
    stages_->setText(Lines.join("\n\n"));
    const auto Location = EnvironmentLocation(Value.scope_ == Scope::System ? Scope::System : Scope::User);
    origin_->setText(tr("%1\n%2\nUTF-16 길이: %3\n%4").arg(Writable ? Location.Path() : source_->PathText())
        .arg(Value.type_ == ValueType::ExpandString ? "REG_EXPAND_SZ" : "REG_SZ").arg(Value.raw_.size()).arg(Description.sourceUrls.join('\n')));
    notice_->hide(); updateExpansion();
}
void CEnvironmentDetailView::updateExpansion()
{
    if (!source_ || !source_->Session() || source_->Scope() == EnvironmentViewScope::History) return;
    const auto Draft = editor_->Draft(); const auto Snapshot = source_->Session()->Snapshot();
    auto Definitions = Snapshot.input_.system_; Definitions.insert(Definitions.end(), Snapshot.input_.user_.begin(), Snapshot.input_.user_.end()); Definitions.push_back(Draft);
    const auto Sensitive = SensitiveVariables(Definitions);
    const auto Available = Draft.scope_ == Scope::System ? Snapshot.merged_.afterSystemStrings_ : Snapshot.merged_.beforeUserExpansion_;
    const auto Probe = source_->PathProbe();
    static const auto Catalog = hc::registry::BuiltinRegistryCatalog::Bundled();
    const auto Description = Catalog.Find(EnvironmentLocation(Draft.scope_ == Scope::System ? Scope::System : Scope::User),
        QString::fromStdWString(Draft.name_), quint32(Draft.type_), QLocale().name().replace('_', '-'));
    const auto Expected = Description.metadata["environmentEditor"].toObject()["expect"].toString();
    editor_->SetResolver([Available, Sensitive, Probe, Expected, Type = Draft.type_](const QString& Raw) {
        hc::ui::PathResolution Result;
        for (const auto& Ref : References(Raw.toStdWString())) if (SensitiveName(Ref) || Sensitive.contains(Ref)) {
            Result.expanded = QStringLiteral("••••••••"); Result.warning = QObject::tr("비밀 변수 참조"); Result.status = hc::ui::PathResolution::Status::Unresolved; return Result;
        }
        bool Missing = false;
        Result.expanded = QString::fromStdWString(Type == ValueType::ExpandString ? ExpandAtStage(Raw.toStdWString(), Available, [&](const auto&) { Missing = true; }) : Raw.toStdWString());
        if (Missing) { Result.warning = QObject::tr("이 단계에서 확장되지 않은 참조"); Result.status = hc::ui::PathResolution::Status::Unresolved; }
        else if (Probe) {
            BudgetedPathProbe Bounded(*Probe);
            const auto Read = Bounded.Inspect(Result.expanded.toStdWString());
            Result.status = Read.status_ == ProbeStatus::Exists ? hc::ui::PathResolution::Status::Exists : Read.status_ == ProbeStatus::Missing ? hc::ui::PathResolution::Status::Missing : hc::ui::PathResolution::Status::Unresolved;
            if (Read.status_ == ProbeStatus::Exists && !Expected.isEmpty()) {
                const auto Relative = Expected;
                const auto Slash = Relative.lastIndexOf(QChar(92));
                const auto Folder = Slash < 0 ? Result.expanded : Result.expanded + QChar(92) + Relative.left(Slash);
                const auto Name = Slash < 0 ? Relative : Relative.mid(Slash + 1);
                const auto Contents = Slash < 0 ? Read : Bounded.Inspect(Folder.toStdWString());
                const bool Found = std::any_of(Contents.files_.begin(), Contents.files_.end(),
                    [&](const auto& File) { return SameName(File, Name.toStdWString()); });
                Result.warning = Found ? QObject::tr("기대 파일 확인: %1").arg(Expected)
                    : Contents.status_ == ProbeStatus::Exists || Contents.status_ == ProbeStatus::Missing
                        ? QObject::tr("기대 파일 없음: %1 · 선택한 폴더를 확인하세요.").arg(Expected)
                        : QObject::tr("기대 파일 확인 불가: %1").arg(Expected);
            }
            if (Read.status_ == ProbeStatus::Denied || Read.status_ == ProbeStatus::Timeout) Result.warning = QObject::tr("접근 불가 또는 시간 초과 · 존재 여부 미확인");
        }
        return Result;
    });
    if (Sensitive.contains(Draft.name_)) { editor_->ShowError(tr("비밀 값을 포함하므로 확장값을 가립니다.")); return; }
    if (Draft.type_ != ValueType::ExpandString) return;
    QStringList Missing;
    const auto Expanded = ExpandAtStage(Draft.raw_, Available, [&](const auto& Name) { Missing.append(QString::fromStdWString(Name)); });
    editor_->ShowError(Missing.isEmpty() ? tr("이 단계의 확장값: %1").arg(QString::fromStdWString(Expanded))
        : tr("이 단계에서 확장되지 않은 참조: %1\n확장값: %2").arg(Missing.join(", "), QString::fromStdWString(Expanded)));
}
bool CEnvironmentDetailView::RequestClose()
{
    if (busy_) { notice_->setText(tr("저장이 끝난 뒤 닫을 수 있습니다.")); notice_->show(); return false; }
    if (!pending_ && !editor_->IsModified()) return true;
    if (hc::ui::MessageDialog::question(this, tr("환경 변수 편집"), tr("저장하지 않은 변경을 버리고 닫을까요?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return false;
    discardDraft(); return true;
}
void CEnvironmentDetailView::CloseView() { if (source_) disconnect(source_, nullptr, this, nullptr); source_.clear(); }
void CEnvironmentDetailView::EnsureKeyboardFocusOnView() const { if (tabs_->currentIndex() == 1) editor_->FocusEditor(); else tabs_->currentWidget()->setFocus(); }
void CEnvironmentDetailView::ShowData(bool Focus) { tabs_->setCurrentIndex(1); if (Focus) EnsureKeyboardFocusOnView(); }
void CEnvironmentDetailView::ShowDescription() { tabs_->setCurrentIndex(0); }
void CEnvironmentDetailView::SetBusy(bool Busy) { busy_ = Busy; editor_->SetBusy(Busy); }
void CEnvironmentDetailView::SaveFinished(const Value& Value, const QString& Error)
{
    SetBusy(false);
    if (!Error.isEmpty()) { editor_->ShowError(Error); notice_->setText(tr("저장하지 못했습니다. 초안은 유지됩니다.")); notice_->show(); return; }
    editor_->AcceptSaved(Value); notice_->hide(); if (source_) source_->Refresh();
}

QJsonObject CEnvironmentDetailView::CaptureView() const
{
    return {{"kind", "environment"}, {"tab", tabs_->currentIndex()}};
}
void CEnvironmentDetailView::RestoreView( const QJsonObject& State )
{
    const int Tab = State["tab"].toInt();
    if( Tab >= 0 && Tab < tabs_->count() ) tabs_->setCurrentIndex( Tab );
}
void CEnvironmentDetailView::ShowExpired( const hc::workspace::Draft& Item, int Days )
{
    if( !pending_ ) recovery_->Expired( Item, Days );
}
void CEnvironmentDetailView::ShowUnreadable( int Count )
{
    if( !pending_ ) recovery_->Unreadable( Count, [this] { recovery_->Clear(); emit removeUnreadableRequested(); } );
}
void CEnvironmentDetailView::discardDraft()
{
    disconnect( waiting_ );
    recovery_->Clear();
    editor_->Discard();
    pending_.reset();
    modified_ = false;
    editor_->setEnabled( true );
    Update();
    emit draftChanged();
}

std::optional<hc::workspace::Draft> CEnvironmentDetailView::CaptureDraft() const
{
    if( pending_ ) return pending_;
    if( !editor_->IsModified() ) return {};
    hc::workspace::Draft Item;
    Item.key_.kind_ = "environment";
    Item.touched_ = QDateTime::currentDateTimeUtc();
    Item.body_ = editor_->CaptureInput();
    Item.title_ = Item.body_["name"].toString();
    return Item;
}
bool CEnvironmentDetailView::RestoreDraft( const hc::workspace::Draft& Item )
{
    if( !source_ || !source_->Session() || busy_ || pending_ || editor_->IsModified() || Item.key_.kind_ != "environment" ) return false;
    pending_ = Item;
    editor_->setEnabled( true );
    if( !editor_->RestoreInput( Item.body_ ) ) { discardDraft(); return false; }
    editor_->setEnabled( false );
    title_->setText( Item.title_ );
    notice_->hide();
    waiting_ = connect( source_->Session(), &EnvironmentSession::Changed, this, &CEnvironmentDetailView::checkDraft );
    source_->RefreshForDraft();
    return true;
}
void CEnvironmentDetailView::checkDraft()
{
    if( !pending_ || !source_ || !source_->Session() || source_->Session()->Pending() ) return;
    disconnect( waiting_ );
    const auto Body = pending_->body_;
    const auto Draft = editor_->Draft();
    const auto& Snapshot = source_->Session()->Snapshot();
    const auto& List = Draft.scope_ == Scope::System ? Snapshot.input_.system_ : Snapshot.input_.user_;
    const auto Current = std::find_if( List.begin(), List.end(), [&]( const auto& V ) { return SameName( V.name_, Draft.name_ ); } );
    const auto Discard = [this] { discardDraft(); };
    const auto Resume = [this] {
        pending_.reset();
        editor_->setEnabled( true );
        modified_ = editor_->IsModified();
        if( modified_ ) updateExpansion();
        else { recovery_->Clear(); Update(); }
        emit draftChanged();
    };
    const auto Edited = Body["text"].toString();
    if( Current == List.end() )
    {
        recovery_->Missing( tr( "%1 변수를 확인할 수 없습니다" ).arg( pending_->title_ ),
                            tr( "고치던 값은 복사하거나 버릴 수 있습니다." ), Edited, Discard );
        return;
    }
    auto Definitions = Snapshot.input_.system_;
    Definitions.insert( Definitions.end(), Snapshot.input_.user_.begin(), Snapshot.input_.user_.end() );
    Definitions.push_back( Draft );
    const bool Hidden = Body["masked"].toBool() || SensitiveVariables( Definitions ).contains( Draft.name_ );
    const auto Display = [Hidden]( const QString& Text ) { return Hidden ? QStringLiteral( "••••••••" ) : Text.left( 512 ); };
    const auto Before = Body["before"].toString(), Now = QString::fromStdWString( Current->raw_ );
    if( Before != Now || Body["type"].toInt() != int( Current->type_ ) )
    {
        recovery_->Conflict( pending_->title_, Display( Before ), tr( "지금 환경 변수" ), Display( Now ), Display( Edited ),
                             [this, Value = *Current, Resume] { editor_->Rebase( Value ); recovery_->Clear(); Resume(); }, Discard );
        return;
    }
    recovery_->Show( tr( "저장하지 않은 변경을 되살렸습니다" ),
                     tr( "%1에 고치던 값입니다. 환경 변수의 값은 아직 %2입니다." ).arg( hc::ui::DraftNotice::Time( *pending_ ), Now.isEmpty() ? tr( "(비어 있음)" ) : Display( Now ) ) );
    Resume();
}
