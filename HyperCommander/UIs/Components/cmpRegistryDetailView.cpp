#include "stdafx.h"
#include "cmpRegistryDetailView.hpp"
#include "detailParts.hpp"
#include "HyperCommander/UIs/registryDraftNotice.hpp"
#include "HyperCommander/UIs/registryDetailLayout.hpp"
#include <QJsonDocument>
#include "HyperCommander/UIs/registryLinkPane.hpp"

/// 모듈
/// UIs
#include "cmpRegistryView.hpp"
#include "HyperCommander/UIs/registryEditors.hpp"
#include "HyperCommander/UIs/registryPolicyEditor.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/system/systemSupport.hpp"
/// 공통 라이브러리
#include "commonLibs/system/registryEnvironment.hpp"
/// 외부 라이브러리
#include <fmwidgets/Label.h>
#include <fmwidgets/ScrollPanel.h>
#include <fmwidgets/ContentStack.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QVBoxLayout>
#include <QStackedWidget>
#include <QFileInfo>
#include <QRegularExpression>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcRegistryDetail, "hc.ui.registryDetail")
using namespace hc::registry;

CRegistryDetailView::CRegistryDetailView(QWidget* Parent) : CViewT(Parent)
{
    viewMode_ = VM_DETAIL; setObjectName("hc.registry.detail");
    title_ = hc::ui::ValueDetailTitle( this );
    useListBackground();
    recovery_ = new hc::ui::DraftNotice( this );
    auto* Layout = hc::ui::ValueDetailBody( this, hc::ui::DetailTitleRow( title_, this ), recovery_ );
    const auto Label = [this] {
        auto* Result = new fm::ui::Label({}, fm::ui::Label::Help, this);
        Result->setTextFormat(Qt::PlainText); Result->setWordWrap(true); Result->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard); return Result;
    };
    subtitle_ = Label(); notice_ = Label();
    for( auto* Field : {subtitle_, notice_} ) Field->setContentsMargins( 16, 0, 16, 8 );
    Layout->addWidget(subtitle_); Layout->addWidget(notice_); subtitle_->hide(); notice_->hide();
    tabs_ = hc::ui::ValueDetailTabs( this ); tabs_->setObjectName("hc.registry.detailTabs"); Layout->addWidget(tabs_, 1);
    // 글 아래에 표를 놓는 쪽( 설명, 키 정보 )
    const auto TextPage = [this](QLabel*& Text, QFormLayout*& Form) {
        auto* Page = new QWidget(this); auto* Column = hc::ui::NewDetailPage(Page);
        Column->setContentsMargins( 16, 16, 16, 16 );
        Text = hc::ui::NewDetailText(Page); Form = hc::ui::NewDetailForm();
        Column->addWidget(Text); Column->addLayout(Form); Column->addStretch(1); return Page;
    };
    auto* DescriptionPage = TextPage(description_, facts_); auto* KeyPage = TextPage(keyInfo_, keyFacts_);
    links_ = new RegistryLinkPane(this);
    links_->setContentsMargins( 16, 16, 16, 16 );
    links_->SetCacheDirectory(QDir(QFileInfo(hc::settings::AppSettings().FileName()).absolutePath()).filePath("registry-cache"));
    links_->SetNavigator([this](const RegistryLink& Link) { emit LinkRequested(Link); });
    editor_ = new RegistryValueEditor(this); policyEditor_ = new RegistryPolicyEditor(this);
    dataPages_ = new fm::ui::ContentStack(this); dataPages_->addWidget(editor_); dataPages_->addWidget(policyEditor_);
    connect(policyEditor_, &RegistryPolicyEditor::SaveRequested, this, [this] {
        if (!busy_ && !pending_) emit PolicySaveRequested();
    });
    connect(policyEditor_, &RegistryPolicyEditor::CancelRequested, this, [this] { if (busy_) emit PolicyCancelRequested(); else Update(); });
    for (const auto& [Page, Text] : {std::pair<QWidget*, QString>{DescriptionPage, tr("설명")}, {links_, tr("연결")}, {dataPages_, tr("데이터")}, {KeyPage, tr("키 정보")}}) {
        auto* Scroll = new fm::ui::ScrollPanel(tabs_); Scroll->setContentWidget(Page); tabs_->addTab(Scroll, Text);
    }
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int Index) { if (Index == 1) links_->Activate(); });
    auto* Actions = new hc::ui::ValueDetailActions( this ); Layout->addWidget( Actions );
    edit_ = Actions->Add("hc.registry.detail.edit", tr("값 편집"), "F4");
    export_ = Actions->Add("hc.registry.detail.export", tr("내보내기"));
    connect(edit_, &QPushButton::clicked, this, [this] { if (source_) emit source_->sigCommandRequested("hc.registry.edit"); });
    connect(export_, &QPushButton::clicked, this, [this] { if (source_) emit source_->sigCommandRequested("hc.registry.export"); });
    const auto Changed = [this](bool) {
        if (pending_) return;
        const bool Modified = editor_->IsModified() || policyEditor_->IsModified();
        if (!Modified && !modified_) return;
        modified_ = Modified;
        if (!Modified) recovery_->Clear();
        emit draftChanged();
    };
    connect(editor_, &RegistryValueEditor::ModifiedChanged, this, Changed);
    connect(editor_, &RegistryValueEditor::caretChanged, this, [this] { if (modified_ && !pending_) emit draftChanged(); });
    connect(policyEditor_, &RegistryPolicyEditor::ModifiedChanged, this, Changed);
    connect(editor_, &RegistryValueEditor::CancelRequested, this, [this] { Update(); });
    connect(editor_, &RegistryValueEditor::SaveRequested, this, [this](const RegistryValue& Original, const RegistryValue& Draft) {
        if (location_ && !busy_ && !pending_) emit SaveRequested(*location_, Original, Draft);
    });
    const auto Environment = QProcessEnvironment::systemEnvironment();
    editor_->SetPathResolver([Environment](const QString& Raw) {
        hc::ui::PathResolution Result; const auto Expanded = ExpandEnvironmentText(Raw, Environment); Result.expanded = Expanded.text;
        if (Raw.isEmpty()) { Result.status = hc::ui::PathResolution::Status::Unresolved; Result.warning = tr("빈 항목 · 실행 프로그램의 현재 폴더에 따라 달라집니다."); }
        else if (Expanded.tooLarge || !Expanded.missing.isEmpty()) {
            Result.status = hc::ui::PathResolution::Status::Unresolved;
            Result.warning = Expanded.tooLarge ? tr("확장 결과가 너무 큽니다.") : tr("현재 프로세스 환경에 없는 변수: %1").arg(Expanded.missing.join(", "));
        } else if (!QDir::isAbsolutePath(Result.expanded)) { Result.status = hc::ui::PathResolution::Status::Unresolved; Result.warning = tr("상대 경로 · 실행 프로그램의 현재 폴더에 따라 달라집니다."); }
        else { Result.status = QFileInfo(Result.expanded).isDir() ? hc::ui::PathResolution::Status::Exists : hc::ui::PathResolution::Status::Missing; Result.warning = tr("현재 프로세스 환경 기준"); }
        return Result;
    });
    connect(editor_, &RegistryValueEditor::ExpansionRequested, this, [this, Environment](const QString& Raw) {
        const auto Generation = ++expansionGeneration_;
        hc::sys::RunAsync(this, [Raw, Environment] { return ExpandEnvironmentText(Raw, Environment); },
            [this, Generation](const EnvironmentExpansion& Result) {
                if (Generation != expansionGeneration_) return;
                const auto Warning = Result.tooLarge ? tr("확장 결과가 너무 큽니다.") : !Result.missing.isEmpty()
                    ? tr("현재 프로세스 환경에 없는 변수: %1").arg(Result.missing.join(", ")) : QString();
                editor_->SetExpandedText(tr("%1 (현재 프로세스 환경 기준)").arg(Result.text), Warning);
            });
    });
    Update();
}
CRegistryView* CRegistryDetailView::Source() const { return source_; }
void CRegistryDetailView::setSubtitle(const QString& Text) { subtitle_->setText(Text); subtitle_->setVisible(!Text.isEmpty()); }
void CRegistryDetailView::showFacts(const QVector<QPair<QString, QString>>& Facts, const QVector<QPair<QString, QString>>& Key, const QString& KeyText)
{
    hc::ui::SetDetailRows(facts_, Facts); hc::ui::SetDetailRows(keyFacts_, Key);
    if (keyInfo_->text() != KeyText) keyInfo_->setText(KeyText);
    keyInfo_->setVisible(!KeyText.isEmpty());
}
void CRegistryDetailView::SetSource(CRegistryView* Source)
{
    if (pending_ && source_ != Source) return;
    if (source_ == Source) return;
    if (source_) disconnect(source_, nullptr, this, nullptr);
    source_ = Source;
    if (Source) {
        connect(Source, &CRegistryView::sigCursorChanged, this, &CRegistryDetailView::Update);
        connect(Source, &CRegistryView::sigSummaryChanged, this, &CRegistryDetailView::Update);
        connect(Source, &QObject::destroyed, this, &CRegistryDetailView::Update);
    }
    Update();
}
void CRegistryDetailView::Update()
{
    if (pending_) return;
    if (modified_ && !recovery_->isHidden() && !busy_) return;
    if (busy_ || editor_->IsModified() || policyEditor_->IsModified()) {
        notice_->setText(busy_ ? tr("저장 중입니다…") : tr("편집 중인 값의 변경을 유지하고 있습니다. 저장하거나 취소한 뒤 다른 항목을 표시합니다."));
        notice_->show(); return;
    }
    notice_->hide(); dataPages_->setCurrentWidget(editor_);
    edit_->setEnabled(source_ && source_->CanExecuteCommand("hc.registry.edit"));
    export_->setEnabled(source_ && source_->CanExecuteCommand("hc.registry.export"));
    const auto Index = source_ ? source_->CurrentSource() : QModelIndex();
    if (!Index.isValid()) {
        shownId_.clear(); location_.reset(); title_->setText(tr("컴퓨터")); setSubtitle({});
        description_->setText(tr("레지스트리의 키 또는 값을 선택하세요.")); links_->SetMessage({}); showFacts({}, {});
        editor_->setEnabled(false); return;
    }
    if (const auto Policy = source_->CurrentPolicy()) {
        shownId_ = Index.data(RegistryTreeModel::IdRole).toString(); location_.reset();
        title_->setText(Policy->policy.title); setSubtitle(RegistryPolicyDefinition::StateText(Policy->observation.state) + " · " + (Policy->machine ? tr("컴퓨터") : tr("사용자")));
        description_->setText(tr("그룹 정책 · ADMX") + "\n\n" + Policy->policy.explanation
            + "\n\n" + tr("지원 대상: %1\n정의: %2\n%3").arg(Policy->policy.supportedOn, Policy->policy.sourcePath, Policy->observation.diagnostic)
            + "\n" + (Policy->observation.local ? tr("로컬 Registry.pol에 대응 항목 있음 · 최종 적용 원본은 별도 확인이 필요합니다.") : tr("실제 값에서 발견 · 적용 원본은 알 수 없습니다.")));
        links_->SetMessage(Policy->policy.key); QStringList Keys;
        for (auto I = Policy->observation.keys.cbegin(); I != Policy->observation.keys.cend(); ++I) {
            Keys.append((Policy->machine ? "HKLM\\" : "HKCU\\") + I.key());
            for (const auto& Value : I->value.values) Keys.append("  " + (Value.name.isEmpty() ? tr("(기본값)") : Value.name));
        }
        showFacts({}, {}, Keys.join('\n')); policyEditor_->SetPolicy(*Policy); dataPages_->setCurrentWidget(policyEditor_); return;
    }
    if ((source_->PoliciesShown() || source_->AutorunsShown() || source_->SearchShown()) && Index.data(RegistryResultModel::GroupRole).toBool()) {
        shownId_.clear(); location_.reset(); title_->setText(Index.data().toString()); setSubtitle({});
        description_->setText(tr("아래 항목을 선택하세요.")); links_->SetMessage({}); showFacts({}, {}); editor_->setEnabled(false); return;
    }
    if (const auto Record = source_->CurrentHistory()) {
        shownId_ = Record->plan.id; location_.reset(); title_->setText(tr("변경 기록"));
        setSubtitle(Record->plan.createdUtc + " · " + Record->state);
        QStringList Lines{tr("백업: %1").arg(Record->directory), tr("완료: %1 / %2단계").arg(Record->completed).arg(Record->plan.steps.size())};
        for (int Row = 0; Row < Record->plan.steps.size() && Row < 100; ++Row) {
            const auto& Step = Record->plan.steps[Row];
            Lines.append(Step.location.Path() + (Step.kind == StepKind::Value ? " › " + (Step.name.isEmpty() ? tr("(기본값)") : Step.name) : QString()));
            if (Step.kind == StepKind::PolicyFile) Lines.append(tr("Registry.pol · 원본/변경 파일이 백업에 포함되어 있습니다."));
            if (Step.kind == StepKind::Value) {
                const auto Format = [](const std::optional<RegistryValue>& Value) {
                    if (!Value) return tr("(없음)");
                    const auto Text = RegistryValueCodec::DecodeText(*Value);
                    const auto Number = RegistryValueCodec::DecodeNumber(*Value);
                    return Text.lossless ? Text.text.left(2048) : Number ? QString::number(Number.value) : QString::fromLatin1(Value->bytes.left(128).toHex(' '));
                };
                Lines.append(Format(Step.before) + QStringLiteral(" → ") + Format(Step.after));
            }
        }
        if (Record->plan.steps.size() > 100) Lines.append(tr("나머지 단계는 백업 파일에 보존되어 있습니다."));
        if (Record->inFlight >= 0 || Record->error) Lines.append(tr("복구 확인이 필요합니다 (오류 %1). 백업과 현재 값을 비교하세요.").arg(Record->error));
        description_->setText(Lines.join('\n')); links_->SetMessage(tr("변경 기록 항목에는 연결 정보가 없습니다."));
        showFacts({}, {{tr("기록 ID"), Record->plan.id}, {tr("백업"), Record->directory}}); editor_->setEnabled(false); return;
    }
    const auto Location = RegistryLocation::Parse(Index.data(RegistryTreeModel::LocationRole).toString(), source_->SelectedRegistryView());
    if (!Location) return;
    location_ = Location; shownId_ = Index.data(RegistryTreeModel::IdRole).toString();
    const bool Value = Index.data(RegistryTreeModel::KindRole).toInt() == int(RegistryTreeModel::Kind::Value);
    const auto Name = Index.data(RegistryTreeModel::ValueNameRole).toString();
    title_->setText(Value ? (Name.isEmpty() ? tr("(기본값)") : Name) : Index.data().toString());
    setSubtitle({});
    const auto Explanation = source_->Descriptions()->Find(*Location, Value ? std::optional<QString>(Name) : std::nullopt,
        Value ? std::optional<quint32>(Index.data(RegistryTreeModel::ValueTypeRole).toUInt()) : std::nullopt);
    QString DescriptionText = Explanation.Known() ? (Explanation.text.isEmpty() ? Explanation.title : Explanation.text)
        : source_->Descriptions()->Loading() ? tr("설명을 불러오는 중…") : tr("알려진 설명이 없습니다.");
    if (const auto Autorun = source_->CurrentAutorun())
        DescriptionText = QStringList{tr("자동 실행 · 보안"), Autorun->category, Autorun->status, Autorun->publisher, Autorun->warning}.filter(QRegularExpression("\\S")).join('\n')
            + (Explanation.Known() ? "\n\n" + DescriptionText : QString());
    description_->setText(DescriptionText);
    // 지금 값과 기본값에는 카탈로그가 아는 뜻을 함께 적는다.
    const auto& Known = Explanation.builtin.metadata;
    const auto Meaning = [&](const QString& Raw) {
        for (const auto& Option : Known["options"].toArray())
            if (const auto Item = Option.toObject(); !Raw.isEmpty() && Item["value"].toVariant().toString() == Raw && !Item["label"].toString().isEmpty())
                return tr("%1 (%2)").arg(Raw, Item["label"].toString());
        return Raw;
    };
    QString Current;
    if (Value) {
        const RegistryValue Raw{Name, Index.data(RegistryTreeModel::ValueTypeRole).toUInt(), Index.data(RegistryTreeModel::RawValueRole).toByteArray()};
        const auto Number = RegistryValueCodec::DecodeNumber(Raw);
        Current = Number ? Meaning(QString::number(Number.value)) : Meaning(RegistryTreeModel::ValuePreview(Raw));
        if (Current.isEmpty()) Current = tr("(비어 있음)");
    }
    const auto Plain = [](const QJsonValue& Item) { return Item.isObject() ? Item.toObject()["value"].toVariant().toString() : Item.toVariant().toString(); };
    const QString Bits = Location->view == View::Native64 ? tr("64비트") : tr("32비트");
    QVector<QPair<QString, QString>> Facts{
        {tr("형식"), Value ? RegistryTreeModel::ValueTypeLabel(Index.data(RegistryTreeModel::ValueTypeRole).toUInt()) : tr("키")},
        {tr("지금 값"), Current}, {tr("기본값"), Meaning(Plain(Known["defaultRule"]))}, {tr("적용되는 때"), Plain(Known["effect"])},
        {tr("위치"), Location->Path()}, {tr("주의"), Explanation.warnings.join('\n')}};
    if (Explanation.Known()) Facts.append({tr("설명 출처"), (Explanation.policyIndexes.isEmpty() ? tr("일반 설정 · 내장 카탈로그") : tr("그룹 정책 · ADMX"))
        + (Explanation.sources.isEmpty() ? QString() : "\n" + Explanation.sources.join('\n'))});
    links_->SetSelection(*Location, Value ? std::optional<RegistryValue>(RegistryValue{Name, Index.data(RegistryTreeModel::ValueTypeRole).toUInt(), Index.data(RegistryTreeModel::RawValueRole).toByteArray()}) : std::nullopt);
    QVector<QPair<QString, QString>> KeyFacts{{tr("경로"), Location->Path()}, {tr("보기"), Bits}};
    if (const auto* Entry = source_->Service()->Cached(*Location); Entry && Entry->loaded) {
        if (Entry->snapshot) {
            const auto& Info = Entry->snapshot.value.info;
            KeyFacts.append({{tr("하위 키"), QString::number(Info.subkeyCount)}, {tr("값"), QString::number(Info.valueCount)}, {tr("링크 키"), Info.link ? tr("예") : tr("아니오")}});
            if (Info.lastWrite) KeyFacts.append({tr("마지막 쓴 시각"), hc::sys::FileTimeText(Info.lastWrite)});
        } else KeyFacts.append({tr("읽기 실패"), hc::sys::Win32ErrorText(Entry->snapshot.error)});
    } else source_->Service()->Request(*Location);
    showFacts(Facts, KeyFacts); editor_->setEnabled(Value);
    if (Value) {
        RegistryValue Raw{Name, Index.data(RegistryTreeModel::ValueTypeRole).toUInt(), Index.data(RegistryTreeModel::RawValueRole).toByteArray()};
        editor_->SetValue(Raw, Name.compare("Path", Qt::CaseInsensitive) == 0 && (Raw.type == REG_SZ || Raw.type == REG_EXPAND_SZ));
    }
}
bool CRegistryDetailView::RequestClose()
{
    if (busy_) { notice_->setText(tr("저장이 끝난 뒤 닫을 수 있습니다.")); notice_->show(); return false; }
    if (!pending_ && !editor_->IsModified() && !policyEditor_->IsModified()) return true;
    if (hc::ui::MessageDialog::question(this, tr("레지스트리 편집"), tr("저장하지 않은 변경을 버리고 닫을까요?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return false;
    discardDraft(); return true;
}
void CRegistryDetailView::CloseView() { if (source_) disconnect(source_, nullptr, this, nullptr); source_.clear(); }
void CRegistryDetailView::EnsureKeyboardFocusOnView() const { if (tabs_->currentIndex() == 2) { if (dataPages_->currentWidget() == policyEditor_) policyEditor_->setFocus(); else editor_->FocusEditor(); } else tabs_->currentWidget()->setFocus(); }
void CRegistryDetailView::ShowData(bool Focus) { tabs_->setCurrentIndex(2); if (Focus) EnsureKeyboardFocusOnView(); }
void CRegistryDetailView::ShowDescription() { tabs_->setCurrentIndex(0); }
void CRegistryDetailView::ShowLinks(bool Follow) { tabs_->setCurrentIndex(1); if (Follow) links_->Follow(); }
void CRegistryDetailView::SetBusy(bool Busy) { busy_ = Busy; editor_->SetBusy(Busy); policyEditor_->SetBusy(Busy); if (Busy) Update(); }
void CRegistryDetailView::PolicySaveFinished(const QString& Error)
{
    SetBusy(false);
    if (!Error.isEmpty()) { policyEditor_->ShowError(Error); notice_->setText(tr("저장에 실패했습니다. 편집 내용은 유지됩니다.")); notice_->show(); return; }
    policyEditor_->Discard(); notice_->hide();
    if (source_) source_->Refresh();
}
void CRegistryDetailView::SaveFinished(const RegistryValue& Value, const QString& Error)
{
    SetBusy(false);
    if (!Error.isEmpty()) { editor_->ShowError(Error); notice_->setText(tr("저장에 실패했습니다. 편집 내용은 유지됩니다.")); notice_->show(); return; }
    editor_->AcceptSaved(Value); notice_->hide();
    if (source_ && location_) source_->Service()->Invalidate(*location_);
}
void CRegistryDetailView::SetDescription(const QString& Text) { description_->setText(Text); }
void CRegistryDetailView::SetLinks(const QString& Text) { links_->SetMessage(Text); }

QJsonObject CRegistryDetailView::CaptureView() const
{
    return {{"kind", "registry"}, {"tab", tabs_->currentIndex()}};
}
void CRegistryDetailView::RestoreView( const QJsonObject& State )
{
    const int Tab = State["tab"].toInt();
    if( Tab >= 0 && Tab < tabs_->count() ) tabs_->setCurrentIndex( Tab );
}
void CRegistryDetailView::ShowExpired( const hc::workspace::Draft& Item, int Days )
{
    if( !pending_ ) recovery_->Expired( Item, Days );
}
void CRegistryDetailView::ShowUnreadable( int Count )
{
    if( !pending_ ) recovery_->Unreadable( Count, [this] { recovery_->Clear(); emit removeUnreadableRequested(); } );
}
void CRegistryDetailView::discardDraft()
{
    disconnect( waiting_ );
    recovery_->Clear();
    editor_->Discard();
    policyEditor_->Discard();
    dataPages_->setEnabled( true );
    pending_.reset();
    modified_ = false;
    editor_->setEnabled( true );
    Update();
    emit draftChanged();
}

std::optional<hc::workspace::Draft> CRegistryDetailView::CaptureDraft() const
{
    if( pending_ ) return pending_;
    hc::workspace::Draft Item;
    Item.key_.kind_ = "registry";
    Item.touched_ = QDateTime::currentDateTimeUtc();
    if( policyEditor_->IsModified() )
    {
        Item.body_ = policyEditor_->CaptureInput();
        Item.title_ = policyEditor_->Entry().policy.title;
    }
    else
    {
        if( !location_ || !editor_->IsModified() ) return {};
        Item.body_ = editor_->CaptureInput();
        Item.body_["path"] = location_->Path();
        Item.body_["view"] = int( location_->view );
        Item.title_ = Item.body_["name"].toString();
        if( Item.title_.isEmpty() ) Item.title_ = tr( "(기본값)" );
    }
    return Item;
}
bool CRegistryDetailView::RestoreDraft( const hc::workspace::Draft& Item )
{
    if( !source_ || busy_ || pending_ || editor_->IsModified() || policyEditor_->IsModified() || Item.key_.kind_ != "registry" ) return false;
    const auto& Body = Item.body_;
    const bool Policy = Body["policy"].isString();
    const auto Target = RegistryLocation::Parse( Body["path"].toString(), Body["view"].toInt() == int( View::Wow32 ) ? View::Wow32 : View::Native64 );
    if( !Policy && ( !Target || !Body["before"].isString() || !Body["name"].isString() ) ) return false;
    pending_ = Item;
    title_->setText( Item.title_ );
    setSubtitle( {} );
    notice_->hide();
    if( Policy )
    {
        dataPages_->setEnabled( false );
        dataPages_->setCurrentWidget( policyEditor_ );
        if( source_->Descriptions()->Loading() )
            connect( source_->Descriptions(), &RegistryDescriptions::Changed, this, [this] {
                if( pending_ && pending_->body_["policy"].isString() && source_ && !source_->PoliciesShown() )
                    source_->Policies()->Reload( source_->Descriptions()->Policies() );
            }, Qt::SingleShotConnection );
        waiting_ = connect( source_->Policies(), &RegistryPolicies::Changed, this, &CRegistryDetailView::checkDraft );
        if( !source_->Policies()->Loading() ) source_->Policies()->Reload( source_->Descriptions()->Policies() );
    }
    else
    {
        location_ = Target;
        dataPages_->setCurrentWidget( editor_ );
        editor_->setEnabled( true );
        if( !editor_->RestoreInput( Body ) ) { discardDraft(); return false; }
        dataPages_->setEnabled( false );
        waiting_ = connect( source_->Service(), &RegistryService::Changed, this, &CRegistryDetailView::checkDraft );
        source_->Service()->Request( *Target, true );
    }
    return true;
}
void CRegistryDetailView::checkDraft()
{
    if( !pending_ || !source_ ) return;
    const auto Body = pending_->body_;
    const auto Time = hc::ui::DraftNotice::Time( *pending_ );
    const auto Discard = [this] { discardDraft(); };
    const auto Resume = [this] {
        pending_.reset();
        dataPages_->setEnabled( true );
        modified_ = editor_->IsModified() || policyEditor_->IsModified();
        if( !modified_ ) { recovery_->Clear(); Update(); }
        emit draftChanged();
    };
    if( Body["policy"].isString() )
    {
        if( source_->Policies()->Loading() || source_->Descriptions()->Loading() ) return;
        disconnect( waiting_ );
        const auto Entry = source_->Policies()->Entry( Body["policy"].toString() );
        const auto Format = []( int State, const QJsonObject& Values ) {
            return RegistryPolicyDefinition::StateText( PolicyState( State ) ) + " " + QString::fromUtf8( QJsonDocument( Values ).toJson( QJsonDocument::Compact ) );
        };
        const auto Edited = Format( Body["state"].toInt(), Body["options"].toObject() );
        if( !Entry )
        {
            recovery_->Missing( tr( "편집하던 정책을 찾을 수 없습니다" ), pending_->title_, Edited, Discard );
            return;
        }
        const auto Current = QJsonObject::fromVariantMap( Entry->observation.options );
        const auto Keep = [this, Entry, Body, Resume] {
            policyEditor_->RestoreInput( *Entry, Body );
            Resume();
        };
        if( int( Entry->observation.state ) != Body["beforeState"].toInt() || Current != Body["before"].toObject() )
        {
            recovery_->Conflict( pending_->title_, Format( Body["beforeState"].toInt(), Body["before"].toObject() ), tr( "지금 정책" ),
                                Format( int( Entry->observation.state ), Current ), Edited,
                                [this, Keep] { recovery_->Clear(); Keep(); }, Discard );
            return;
        }
        recovery_->Show( tr( "저장하지 않은 변경을 되살렸습니다" ), tr( "%1에 고치던 값입니다." ).arg( Time ) );
        Keep();
        return;
    }
    const auto* Cached = source_->Service()->Cached( *location_ );
    if( !Cached || !Cached->loaded || Cached->pending ) return;
    disconnect( waiting_ );
    const auto& Read = Cached->snapshot;
    const auto& Values = Read.value.values;
    const auto Name = Body["name"].toString();
    const auto Current = std::find_if( Values.cbegin(), Values.cend(), [&]( const auto& V ) { return V.name.compare( Name, Qt::CaseInsensitive ) == 0; } );
    const auto Edited = Body.contains( "bytes" ) ? QString::fromLatin1( QByteArray::fromBase64( Body["bytes"].toString().toLatin1() ).toHex( ' ' ) ) : Body["text"].toString();
    if( !Read || Read.value.info.link || Current == Values.cend() )
    {
        const bool Missing = Read.error == ERROR_FILE_NOT_FOUND || Read.error == ERROR_PATH_NOT_FOUND;
        const auto Title = Missing ? tr( "%1 키가 없습니다" ).arg( location_->key ) : tr( "%1 값을 확인할 수 없습니다" ).arg( pending_->title_ );
        const auto Detail = Missing && source_->PathText() != location_->Path()
            ? tr( "남아 있는 가장 가까운 상위 키를 골랐습니다. 고치던 값은 %1 = %2입니다." )
            : tr( "고치던 값은 %1 = %2입니다." );
        recovery_->Missing( Title, Detail.arg( pending_->title_, Edited.left( 128 ) ), Edited, Discard );
        return;
    }
    const RegistryValue Before{Name, quint32( Body["beforeType"].toInteger() ), QByteArray::fromBase64( Body["before"].toString().toLatin1() )};
    const auto Now = RegistryTreeModel::ValuePreview( *Current );
    if( Before != *Current )
    {
        recovery_->Conflict( pending_->title_, RegistryTreeModel::ValuePreview( Before ), tr( "지금 레지스트리" ), Now, Edited.left( 512 ),
                             [this, Value = *Current, Resume] { editor_->Rebase( Value ); recovery_->Clear(); Resume(); }, Discard );
        return;
    }
    recovery_->Show( tr( "저장하지 않은 변경을 되살렸습니다" ),
                     tr( "%1에 고치던 값입니다. 레지스트리의 값은 아직 %2입니다." ).arg( Time, Now.isEmpty() ? tr( "(비어 있음)" ) : Now ) );
    Resume();
}
