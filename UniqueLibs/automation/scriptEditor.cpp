#include "stdafx.h"
#include "scriptEditor.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/tag/fieldPresentation.hpp"
#include "core/ThemeManager.h"
#include "text/ScintillaEditorSettings.h"
#include "text/ScintillaQtDirectBackend.h"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <Scintilla.h>
#include <SciLexer.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcScriptEditor,"hc.script.editor")

namespace hc::automation
{
    namespace
    {
        constexpr int ErrorMarker=18, WarningMarker=19;
        QString q(std::string_view S) { return QString::fromUtf8(S.data(),qsizetype(S.size())); }
    }

    ScriptEditor::ScriptEditor(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("hc.automation.source");
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(0,0,0,0);
        Layout->setSpacing(0);
        finder_ = new QWidget(this);
        auto* Row = new QHBoxLayout(finder_);
        Row->setContentsMargins(4,3,4,3);
        pattern_ = new QLineEdit(finder_);
        pattern_->setObjectName("hc.script.find");
        theme::BindCodeFont(pattern_);
        pattern_->setPlaceholderText(tr("찾기"));
        Row->addWidget(pattern_);
        const auto Button = [&](const QString& Text,auto Fn) {
            auto* B = new QPushButton(Text,finder_);
            B->setAutoDefault(false);
            Row->addWidget(B);
            connect(B,&QPushButton::clicked,this,Fn);
        };
        Button(tr("이전"),[this] { search(false); });
        Button(tr("다음"),[this] { search(true); });
        Button(tr("닫기"),[this] { finder_->hide(); setFocus(); });
        connect(pattern_,&QLineEdit::returnPressed,this,[this] { search(true); });
        pattern_->installEventFilter(this);
        Layout->addWidget(finder_);
        finder_->hide();

        engine_ = new ScintillaQtDirectBackend(this,this);
        auto* View = engine_->widget();
        View->setObjectName("hc.script.code");
        Layout->addWidget(View,1);
        setFocusProxy(View);
        View->installEventFilter(this);
        auto Settings=ScintillaEditorSettings::standard();
        using Line=hc::document::CurrentLineStyle;
        auto& Current=Settings.currentLineStyle_;
        Current.fill_=Line::Alternate;
        Current.shape_=Line::Row;
        Current.edge_=Line::NoEdge;
        Current.bar_=0;
        Current.gutter_=Current.number_=Line::Highlight;
        Current.inactive_=Line::Keep;
        engine_->applySettings(Settings);
        completion_ = new document::CompletionPopupWidget(this);
        completion_->setObjectName("hc.script.completion");
        completion_->setFooterVisible(true);
        tip_ = new QFrame(this);
        tip_->setAttribute(Qt::WA_ShowWithoutActivating);
        auto* Box=new QVBoxLayout(tip_);
        Box->setContentsMargins(12,7,10,7);
        Box->setSpacing(4);
        heading_=new QLabel(tip_);
        heading_->setObjectName("hc.script.tip.heading");
        heading_->setTextFormat(Qt::RichText);
        hint_=new QLabel(tip_);
        hint_->setTextFormat(Qt::PlainText);
        fix_=new QLabel(tip_);
        fix_->setObjectName("hc.script.fix");
        fix_->setTextFormat(Qt::RichText);
        fix_->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
        connect(fix_,&QLabel::linkActivated,this,[this] { ShowProblem(issue_,true); });
        fix_->hide();
        Box->addWidget(heading_);
        Box->addWidget(hint_);
        Box->addWidget(fix_);
        // These windows must leave keyboard input and IME composition on the
        // editor even on platforms that activate a floating tool on show.
        completion_->setWindowFlag(Qt::WindowDoesNotAcceptFocus);
        tip_->setWindowFlags(Qt::ToolTip|Qt::FramelessWindowHint|Qt::NoDropShadowWindowHint|Qt::WindowDoesNotAcceptFocus);
        tip_->setObjectName("hc.script.tip");
        connect(completion_,&document::CompletionPopupWidget::itemSelected,this,&ScriptEditor::insert);
        connect(completion_,&document::CompletionPopupWidget::currentItemChanged,this,
            [this](const document::CompletionDisplayItem& Item) { showHelp(owner_+Item.label); });
        debounce_ = new QTimer(this);
        debounce_->setSingleShot(true);
        debounce_->setInterval(280);
        connect(debounce_,&QTimer::timeout,this,&ScriptEditor::Check);
        connect(engine_,&ITextEditorBackend::textChanged,this,[this] {
            if (!composing_) debounce_->start();
            emit Edited();
        });
        connect(engine_,&ITextEditorBackend::cursorPositionChanged,this,[this] {
            emit Moved();
        });
        // Scintilla can report a caret move and an automatic scroll together.
        // Anchor the calltip after that update has invalidated the old popup.
        connect(engine_,&ITextEditorBackend::cursorPositionChanged,this,[this] {
            if (!composing_ && !completion_->isActive() && !engine_->hasSelectedText()) showTip();
        },Qt::QueuedConnection);
        connect(engine_,&ScintillaQtDirectBackend::charAdded,this,[this](int Ch) {
            if (composing_ || profile_=="dsl") return;
            if (Ch=='.' || Ch==':' || completion_->isActive()) Complete();
            else showTip();
        });
        connect(engine_,&ITextEditorBackend::viewportScrolled,this,&ScriptEditor::hidePopups);
        auto& Manager=fm::style::ThemeManager::instance();
        connect(&Manager,&fm::style::ThemeManager::changed,this,&ScriptEditor::theme);
        connect(&Manager,&fm::style::ThemeManager::fontsChanged,this,&ScriptEditor::theme);
        SetProfile("dsl");
    }

    void ScriptEditor::theme()
    {
        const bool Dark=fm::style::ThemeManager::instance().effectiveVariant()==fm::style::Variant::Dark;
        ThemeManager::instance().setTheme(Dark ? ThemeManager::Dark : ThemeManager::Light);
        engine_->applyThemeColors(Dark);
        const auto Font=hc::theme::CodeFont();
        engine_->setEditorFont(Font);
        // Scintilla's fractional sizes use hundredths of a point at logical DPI.
        const auto Size=qRound(Font.pointSizeF()>0 ? 100.0*Font.pointSizeF() : 7200.0*Font.pixelSize()/logicalDpiY());
        for (int I=0; I<=STYLE_MAX; ++I) engine_->Send(SCI_STYLESETSIZEFRACTIONAL,I,Size);
        engine_->Send(SCI_STYLESETFORE,STYLE_LINENUMBER,Dark ? 0xa99889 : 0x817668);
        // The popups keep a window palette from construction. Refresh both
        // the frame and the unfocused list whenever the host changes theme.
        auto Colors=palette();
        const auto Surface=ThemeManager::instance().color("common.surface");
        const auto Text=ThemeManager::instance().foregroundColor();
        Colors.setColor(QPalette::Window,Surface);
        Colors.setColor(QPalette::Base,Surface);
        Colors.setColor(QPalette::WindowText,Text);
        Colors.setColor(QPalette::Text,Text);
        Colors.setColor(QPalette::HighlightedText,Text);
        using T=fm::style::Token;
        const auto& C=fm::style::ThemeManager::instance().colors();
        const auto Row=Dark ? C[T::WarnBg] : QColor("#fff8dc");
        engine_->SetCurrentLineColors({{},Row,C[T::Fg],{},Row,C[T::Fg],Row,C[T::Accent]});
        if (profile_!="dsl") {
            // LexLua recognises qualified identifiers in its eighth word list.
            QByteArray Names;
            for (const auto& Entry : script::Catalog) if (Entry.name_.starts_with("hc.")) {
                Names.append(Entry.name_.data(),qsizetype(Entry.name_.size()));
                Names.append(' ');
            }
            engine_->Send(SCI_SETKEYWORDS,7,reinterpret_cast<qintptr>(Names.constData()));
            const auto Api=ThemeManager::instance().color("text.lexer.function");
            engine_->Send(SCI_STYLESETFORE,SCE_LUA_WORD8,Api.red()|(Api.green()<<8)|(Api.blue()<<16));
            engine_->Send(SCI_STYLESETWEIGHT,SCE_LUA_WORD,QFont::DemiBold);
            for (auto Style : {SCE_LUA_COMMENT,SCE_LUA_COMMENTLINE,SCE_LUA_COMMENTDOC})
                engine_->Send(SCI_STYLESETITALIC,Style,true);
            engine_->Send(SCI_COLOURISE,0,-1);
        }
        completion_->setPalette(Colors);
        if (auto* List=completion_->findChild<QListWidget*>()) {
            List->setPalette(Colors);
            List->viewport()->setPalette(Colors);
            List->viewport()->setAutoFillBackground(true);
            List->setStyleSheet(QStringLiteral("QListWidget{background:%1;color:%2;border:none;"
                "selection-color:%2;selection-background-color:%3;}")
                .arg(Surface.name(),Text.name(),C[T::AccentSoft].name()));
        }
        tip_->setPalette(Colors);
        auto NameFont=Font;
        NameFont.setWeight(QFont::DemiBold);
        completion_->setFont(NameFont);
        if (auto* List=completion_->findChild<QListWidget*>()) List->setFont(NameFont);
        if (auto* Footer=completion_->findChild<QLabel*>("completionFooter")) {
            Footer->setFont(Font);
            Footer->setWordWrap(true);
        }
        completion_->setDetailFont(Font);
        tip_->setFont(Font);
        hidePopups();
        engine_->setIndicatorStyle(ErrorMarker,INDIC_SQUIGGLE,QColor(Dark ? "#ff9981" : "#b7410e"));
        engine_->setIndicatorStyle(WarningMarker,INDIC_SQUIGGLE,QColor(Dark ? "#eac778" : "#97600a"));
    }

    void ScriptEditor::SetProfile(const QString& Name)
    {
        profile_=Name;
        hidePopups();
        engine_->applyLanguage(Name=="dsl" ? "None" : "Lua");
        theme();
        Check();
    }
    QString ScriptEditor::Text() const { return engine_->text(); }
    void ScriptEditor::SetText(const QString& Text)
    {
        hidePopups();
        engine_->setText(Text);
        engine_->setModified(false);
        engine_->setCursorPosition(0,0);
        Check();
    }
    void ScriptEditor::ReplaceText(const QString& Text)
    {
        if (engine_->isReadOnly() || Text==this->Text()) return;
        engine_->Send(SCI_BEGINUNDOACTION);
        engine_->Send(SCI_SELECTALL);
        engine_->Send(SCI_REPLACESEL,0,reinterpret_cast<qintptr>(Text.toUtf8().constData()));
        engine_->Send(SCI_ENDUNDOACTION);
        Check();
    }
    void ScriptEditor::SetReadOnly(bool ReadOnly) { engine_->setReadOnly(ReadOnly); }
    int ScriptEditor::cursor() const { return int(engine_->Send(SCI_GETCURRENTPOS)); }
    void ScriptEditor::SetCursor(int Position)
    {
        const auto Byte=Text().left(Position).toUtf8().size();
        engine_->Send(SCI_GOTOPOS,Byte);
    }
    QLabel* ScriptEditor::LanguageBadge() const { return engine_->widget()->findChild<QLabel*>("caretLanguageTag"); }
    QString ScriptEditor::Position() const
    {
        const auto Line=engine_->lineFromPosition(cursor());
        return tr("줄 %1, 열 %2").arg(Line+1).arg(engine_->columnFromPosition(cursor())+1);
    }
    QPoint ScriptEditor::anchor(int At) const
    {
        if (At<0) At=cursor();
        auto* View=qobject_cast<QAbstractScrollArea*>(engine_->widget());
        return (View ? View->viewport() : engine_->widget())->mapToGlobal(
            engine_->pointFromPosition(At)+QPoint(0,engine_->textHeight(engine_->lineFromPosition(At))+3));
    }

    void ScriptEditor::Check()
    {
        debounce_->stop();
        if (issue_>=0) hidePopups();
        const auto Source=Text();
        problems_=profile_=="dsl" ? QList<Problem>{} : language_.Diagnose(Source,profile_=="rule");
        engine_->clearAllIndicator(ErrorMarker);
        engine_->clearAllIndicator(WarningMarker);
        for (const auto& P : problems_) {
            const auto Offset=Source.left(P.offset_).toUtf8().size();
            const auto Size=Source.mid(P.offset_,P.length_).toUtf8().size();
            engine_->applyIndicator(P.warning_ ? WarningMarker : ErrorMarker,int(Offset),int(Size));
        }
        emit Checked();
    }

    void ScriptEditor::ShowProblem(int Index, bool Fix)
    {
        if (Index<0 || Index>=problems_.size()) return;
        const auto P=problems_[Index];
        const auto Source=Text();
        const int Start=int(Source.left(P.offset_).toUtf8().size());
        engine_->ensureLineVisible(engine_->lineFromPosition(Start));
        engine_->setSelectionByPos(Start,Start+int(Source.mid(P.offset_,P.length_).toUtf8().size()));
        setFocus();
        if (Fix && !P.fix_.isEmpty() && !engine_->isReadOnly()) {
            engine_->Send(SCI_REPLACESEL,0,reinterpret_cast<qintptr>(P.fix_.toUtf8().constData()));
            Check();
        } else {
            showHelp(Source.mid(P.offset_,P.length_));
            const auto Title=P.message_.contains(" · ") ? P.message_.section(" · ",0,0) : tr("Lua 문법");
            heading_->setText((P.warning_ ? tr("경고 · ") : tr("오류 · "))+Title.toHtmlEscaped());
            hint_->setText(P.message_.contains(" · ") ? P.message_.section(" · ",1) : P.message_);
            showCard(Start,Index);
        }
    }

    void ScriptEditor::Find()
    {
        hidePopups();
        if (engine_->hasSelectedText()) pattern_->setText(engine_->selectedText());
        finder_->show();
        pattern_->setFocus();
        pattern_->selectAll();
    }
    void ScriptEditor::search(bool Forward)
    {
        if (pattern_->text().isEmpty()) return;
        const bool Found=engine_->findFirst(pattern_->text(),false,false,false,true,Forward);
        pattern_->setToolTip(Found ? QString{} : tr("일치하는 내용이 없습니다."));
        if (!Found) QApplication::beep();
    }
    void ScriptEditor::Fold(bool Contract) { engine_->FoldAll(Contract); }
    void ScriptEditor::hidePopups() { issue_=-1; completion_->hide(); tip_->hide(); }

    void ScriptEditor::Complete()
    {
        if (profile_=="dsl" || composing_ || engine_->isReadOnly()) return;
        auto List=language_.Complete(QString::fromUtf8(engine_->textRangeUtf8(0,cursor())),fields_);
        hidePopups();
        if (List.items_.isEmpty()) return;
        prefix_=List.prefix_;
        owner_=List.owner_;
        const auto& C=fm::style::ThemeManager::instance().colors();
        using T=fm::style::Token;
        QHash<int,QIcon> Icons;
        for (auto& Item : List.items_) {
            if (!Icons.contains(Item.kind)) {
                QPixmap Pix(32,32);
                Pix.fill(Qt::transparent);
                QPainter Painter(&Pix);
                Painter.setRenderHint(QPainter::Antialiasing);
                Painter.scale(2,2);
                Painter.setPen(QPen(C[Item.kind==5 ? T::Accent : Item.kind==3 ? T::Ok : T::Warn],1.35));
                Painter.drawPolygon(QPolygonF{{8,1.5},{14.5,8},{8,14.5},{1.5,8}});
                if (Item.kind==3) Painter.drawEllipse(QPointF(8,8),1.65,1.65);
                if (Item.kind==2) Painter.drawLine(5,8,11,8);
                Painter.end();
                Icons.insert(Item.kind,QIcon(Pix));
            }
            Item.icon=Icons.value(Item.kind);
        }
        completion_->setItems(List.items_);
        completion_->updateFilter(prefix_);
        if (completion_->visibleCount()) {
            completion_->showAt(anchor());
            showHelp(owner_+completion_->currentItem().label);
        }
    }

    void ScriptEditor::insert(const QString& Text)
    {
        const auto End=cursor();
        const auto Start=End-int(prefix_.toUtf8().size());
        if (Start<0 || engine_->textRangeUtf8(Start,End)!=prefix_.toUtf8()) return;
        engine_->setSelectionByPos(Start,End);
        engine_->Send(SCI_REPLACESEL,0,reinterpret_cast<qintptr>(Text.toUtf8().constData()));
        hidePopups();
    }

    void ScriptEditor::showCard(int At,int ProblemIndex)
    {
        using T=fm::style::Token;
        const auto& Manager=fm::style::ThemeManager::instance();
        const auto& C=Manager.colors();
        const bool Dark=Manager.effectiveVariant()==fm::style::Variant::Dark;
        const bool Issue=ProblemIndex>=0;
        QColor Back=Dark ? C[T::WarnBg] : QColor("#fffbe6");
        QColor Border=Dark ? C[T::WarnLine] : QColor("#d8c78a");
        auto Font=hc::theme::CodeFont();
        hint_->setFont(QApplication::font());
        fix_->hide();
        issue_=ProblemIndex;
        if (Issue) {
            const auto& P=problems_[ProblemIndex];
            Back=C[P.warning_ ? T::WarnBg : T::DangerBg];
            Border=C[P.warning_ ? T::Warn : T::Danger];
            Font=QApplication::font();
            Font.setWeight(QFont::DemiBold);
            if (!P.fix_.isEmpty()) {
                fix_->setFont(QApplication::font());
                fix_->setText(tr("<a href='fix' style='color:%1'>빠른 수정: %2 로 바꾸기</a> &nbsp; Alt+Enter")
                    .arg(C[T::AccentFg].name(),P.fix_.toHtmlEscaped()));
                fix_->show();
            }
        }
        heading_->setFont(Font);
        auto Palette=palette();
        Palette.setColor(QPalette::Window,Back);
        Palette.setColor(QPalette::WindowText,C[T::Fg]);
        tip_->setPalette(Palette);
        tip_->setStyleSheet(QString("QFrame[objectName='hc.script.tip']{background:%1;border:1px solid %2;border-left-width:%3px;border-radius:4px;}")
            .arg(Back.name(),Border.name()).arg(Issue ? 3 : 1));
        const int Width=qMax(120,width()-8);
        heading_->setWordWrap(false);
        hint_->setWordWrap(false);
        for (auto* Label : {heading_,hint_,fix_}) {
            Label->setMaximumWidth(Width-26);
            Label->setWordWrap(Label->sizeHint().width()>Width-26);
        }
        tip_->layout()->activate();
        tip_->adjustSize();
        auto Pos=anchor(At);
        const auto Origin=mapToGlobal(QPoint());
        Pos.setX(qBound(Origin.x()+2,Pos.x(),qMax(Origin.x()+2,Origin.x()+width()-tip_->width()-3)));
        if (Pos.y()+tip_->height()>Origin.y()+height())
            Pos.setY(qMax(Origin.y(),Pos.y()-engine_->textHeight(engine_->lineFromPosition(At))-tip_->height()-6));
        tip_->move(Pos);
        tip_->show();
        tip_->raise();
    }

    void ScriptEditor::showTip()
    {
        if (profile_=="dsl" || !engine_->widget()->hasFocus() || composing_) return;
        if (issue_>=0 && tip_->isVisible() && engine_->hasSelectedText()) return;
        const auto Call=language_.Tip(QString::fromUtf8(engine_->textRangeUtf8(0,cursor())));
        if (!Call.entry_) { tip_->hide(); return; }
        const auto& Api=*Call.entry_;
        const auto& C=fm::style::ThemeManager::instance().colors();
        auto Params=q(Api.params_).toHtmlEscaped().split(", ");
        const int N=qMin(Call.argument_,int(Params.size())-1);
        if (N>=0) Params[N]=QString("<span style='color:%1;font-weight:600'>%2</span>")
            .arg(C[fm::style::Token::AccentFg].name(),Params[N]);
        heading_->setText(q(Api.name_).toHtmlEscaped()+"("+Params.join(", ")+")");
        const auto Hint=q(Api.arguments_).split(" / ").value(N,q(Api.description_));
        hint_->setText(Hint.contains(" · ") ? Hint.section(" · ",1) : Hint);
        showCard(int(Text().left(Call.offset_).toUtf8().size()));
        showHelp(q(Api.name_));
    }

    void ScriptEditor::showHelp(const QString& Name)
    {
        const auto& C=fm::style::ThemeManager::instance().colors();
        using T=fm::style::Token;
        const auto Accent=C[T::AccentFg].name(), Muted=C[T::Fg2].name();
        const auto CodeFont=hc::theme::CodeFont();
        const auto Code=[&](const QString& S,bool Highlight=false) {
            return QString("<span style=\"font-family:'%1';font-size:%2px;color:%3\">%4</span>")
                .arg(CodeFont.family().toHtmlEscaped()).arg(QFontInfo(CodeFont).pixelSize())
                .arg(Highlight ? Accent : C[T::Fg].name(),S.toHtmlEscaped());
        };
        const auto Section=[&](const QString& S) {
            return QString("<p style='margin-top:12px;margin-bottom:4px;font-weight:600;color:%1'>%2</p>").arg(Muted,S.toHtmlEscaped());
        };
        const auto Summary=[&](const QString& S) {
            return QString("<span style='color:%1'>%2</span>").arg(Muted,S.toHtmlEscaped());
        };
        if (const auto* Api=language_.Find(Name)) {
            const bool Rule=profile_=="rule";
            auto Body=Summary(Api->mode_=="manual" ? tr("즉시 실행 · 수동 전용") :
                Api->mode_=="rule" ? tr("계획 · 규칙 모드 전용") : tr("수동 · 규칙 모드"));
            if (!Api->Allowed(Rule)) {
                Body+=QString(" · <span style='color:%1;font-weight:600'>%2</span>").arg(C[T::Warn].name(),
                    Rule ? tr("규칙 모드에서 사용 불가") : tr("수동 모드에서 사용 불가"));
            }
            Body+="<p>"+q(Api->description_).toHtmlEscaped()+"</p>";
            const auto Params=q(Api->params_).split(", ",Qt::SkipEmptyParts);
            const auto Args=q(Api->arguments_).split(" / ");
            if (!Params.isEmpty()) {
                Body+=Section(tr("매개변수"))+"<table width='100%' cellspacing='3' cellpadding='1'>";
                for (int I=0;I<Params.size();++I) {
                    const auto Description=Args.value(I);
                    Body+="<tr><td valign='top'>"+Code(Params[I],true)+"</td><td>"+
                        (Description.contains(" · ") ? Description.section(" · ",1) : Description).toHtmlEscaped()+"</td></tr>";
                }
                Body+="</table>";
            }
            Body+=Section(tr("반환"))+Code(q(Api->result_));
            if (Rule && Name.startsWith("hc.fs.")) {
                if (const auto* Alternative=language_.Find("plan:"+Name.section('.',-1)))
                    Body+=Section(tr("대신 쓸 것"))+Code(q(Alternative->example_));
            }
            Body+=Section(tr("예제"))+Code(q(Api->example_));
            emit Documentation(language_.Signature(*Api),Body);
            return;
        }
        auto Key=Name;
        if (Key.startsWith("m.")) Key.remove(0,2);
        if (Key.startsWith("t.")) Key.replace(0,2,"tag.");
        if (Key.startsWith("photo.") || Key.startsWith("video.")) Key.prepend("tag.");
        const auto* Field=tag::Definition(Key);
        if (!Field) return;
        const auto Caption=tag::FieldCaption(Key);
        auto Details=Summary(LuaLanguageService::FieldType(Key)+" · "+LuaLanguageService::Provider(Key)+" · "+
            (Field->technical_ || (!tag::EditableFields(tag::Kind::Audio,true).contains(Key) &&
            !tag::EditableFields(tag::Kind::Photo,true).contains(Key) && !tag::EditableFields(tag::Kind::Video,true).contains(Key))
                ? tr("읽기 전용") : tr("지원 형식에서 쓰기 가능")));
        Details+="<p>"+tr("파일 형식에 맞는 원본 키에서 %1 값을 읽습니다.").arg(Caption.toHtmlEscaped());
        if (Field->multiple_) Details+=" "+tr("여러 값은 Lua 배열로 반환합니다.");
        if (Field->technical_) Details+=" "+tr("미디어 분석으로 얻는 기술 정보입니다.");
        Details+="</p>";
        QStringList Keys;
        const auto Id=Key=="tag.year" ? QStringLiteral("tag.date") : Key;
        const auto Add=[&](const QString& Scheme,const QString& Value) {
            const auto Label=Scheme+"."+Value;
            if (!Keys.contains(Label,Qt::CaseInsensitive)) Keys.append(Label);
        };
        for (const auto& Mapping : tag::CommonKeys)
            if (q(Mapping.field_)==Id) Add(q(Mapping.scheme_),q(Mapping.name_));
        const auto Audio=tag::AudioProperties().value(Id);
        if (!Audio.isEmpty() && tag::EditableFields(tag::Kind::Audio,true).contains(Key)) {
            Add("vorbis",Audio);
            Add("ape",Audio);
        }
        if (tag::EditableFields(tag::Kind::Photo,true).contains(Key)) {
            const auto Photo=tag::PhotoProperties({{Key,{}}});
            for (auto It=Photo.cbegin();It!=Photo.cend();++It) Add("xmp",It.key());
        }
        if (!Keys.isEmpty()) {
            Details+=Section(tr("원본 키"));
            for (const auto& Label : Keys) Details+=Code(Label)+"<br>";
        }
        Details+=Section(tr("같은 필드"))+tr("열 · 태그 › %1").arg(Caption.toHtmlEscaped())+"<br>"+
            tr("마스크 토큰")+" "+Code("[="+Key+"]");
        emit Documentation("m."+Key,Details);
    }

    void ScriptEditor::Help()
    {
        const int Pos=int(QString::fromUtf8(engine_->textRangeUtf8(0,cursor())).size());
        const auto Name=language_.Symbol(Text(),Pos);
        if (language_.Find(Name) || Name.contains('.')) showHelp(Name);
        else {
            const auto Call=language_.Tip(Text().left(Pos));
            showHelp(Call.entry_ ? q(Call.entry_->name_) : "hc.meta.read");
        }
    }

    bool ScriptEditor::eventFilter(QObject* Watched, QEvent* Event)
    {
        if (Event->type()==QEvent::InputMethod) {
            composing_=!static_cast<QInputMethodEvent*>(Event)->preeditString().isEmpty();
            hidePopups();
            if (composing_) debounce_->stop(); else debounce_->start();
        }
        if (Event->type()==QEvent::FocusOut) { composing_=false; hidePopups(); }
        if (Event->type()!=QEvent::KeyPress || composing_) return QWidget::eventFilter(Watched,Event);
        auto* Key=static_cast<QKeyEvent*>(Event);
        if (Watched==pattern_) {
            if (Key->key()!=Qt::Key_Escape) return false;
            finder_->hide();
            setFocus();
            return true;
        }
        if (completion_->isActive() && completion_->handleKeyPress(Key)) return true;
        if (Key->matches(QKeySequence::Find)) { Find(); return true; }
        if (Key->key()==Qt::Key_F3) { search(!(Key->modifiers()&Qt::ShiftModifier)); return true; }
        if (Key->key()==Qt::Key_Escape && (tip_->isVisible() || finder_->isVisible())) {
            hidePopups(); finder_->hide(); return true;
        }
        if (Key->modifiers()==Qt::ControlModifier && Key->key()==Qt::Key_Space) { Complete(); return true; }
        if (Key->modifiers()==Qt::AltModifier && Key->key()==Qt::Key_Return) {
            const int Pos=int(QString::fromUtf8(engine_->textRangeUtf8(0,cursor())).size());
            for (int I=0; I<problems_.size(); ++I) {
                const auto& P=problems_[I];
                if (!P.fix_.isEmpty() && Pos>=P.offset_ && Pos<=P.offset_+P.length_) { ShowProblem(I,true); break; }
            }
            return true;
        }
        if (Key->modifiers()==(Qt::ControlModifier|Qt::ShiftModifier) &&
            (Key->key()==Qt::Key_BracketLeft || Key->key()==Qt::Key_BracketRight)) {
            Fold(Key->key()==Qt::Key_BracketLeft); return true;
        }
        return false;
    }
}
