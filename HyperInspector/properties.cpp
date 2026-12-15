#include "stdafx.h"
#include "properties.hpp"
#include "gridAdapter.hpp"

/// 외부 라이브러리
#include <ScintillaEditBase.h>
#include <Scintilla.h>

namespace hc::inspector
{
    bool Sensitive(const QWidget* Widget)
    {
        for (auto* W = Widget; W; W = W->parentWidget()) {
            if (W->property("hc.sensitive").toBool()) return true;
            if (const auto* Edit = qobject_cast<const QLineEdit*>(W); Edit && Edit->echoMode() != QLineEdit::Normal) return true;
        }
        return false;
    }

    QString Display(const QVariant& V)
    {
        switch (V.typeId()) {
        case QMetaType::QColor: return V.value<QColor>().isValid() ? V.value<QColor>().name(QColor::HexArgb) : QStringLiteral("기본값");
        case QMetaType::QFont: return V.value<QFont>().toString();
        case QMetaType::QRect: {
            const auto R = V.toRect();
            return QString("%1, %2 · %3 × %4").arg(R.x()).arg(R.y()).arg(R.width()).arg(R.height());
        }
        case QMetaType::QSize: return QString("%1 × %2").arg(V.toSize().width()).arg(V.toSize().height());
        case QMetaType::QPoint: return QString("%1, %2").arg(V.toPoint().x()).arg(V.toPoint().y());
        default: return V.canConvert<QString>() ? V.toString().left(2048) : QStringLiteral("—");
        }
    }

    QJsonObject Field::Describe() const
    {
        return {{"group",group_},{"key",name_},{"source",source_},{"value",Display(value_)},
            {"type",QString::fromLatin1(value_.typeName())},{"edit",bool(set_)},{"min",min_},{"max",max_},{"choices",QJsonArray::fromStringList(choices_)}};
    }

    static ScintillaEditBase* editor(QObject* Object)
    {
        return qobject_cast<ScintillaEditBase*>(Object);
    }

    QWidget* Inspectable(QWidget* Widget)
    {
        if (Widget) {
            auto* E=editor(Widget->parentWidget());
            if (E && E->viewport()==Widget) return E;
        }
        return Widget;
    }

    static QColor sciColor(quint32 Raw)
    {
        return QColor(Raw & 255, Raw >> 8 & 255, Raw >> 16 & 255);
    }

    static quint32 sciRgb(const QColor& C)
    {
        return C.red() | (C.green() << 8) | (C.blue() << 16);
    }

    static void scintilla(Fields& Out, ScintillaEditBase* E, int Requested = -1)
    {
        const auto Pos = E->send(SCI_GETCURRENTPOS);
        const auto Style = E->send(SCI_GETSTYLEAT, Pos);
        const auto Info = [&](QString Name, qint64 V) {
            Out.append(Field{"Scintilla · 위치",Name,"SCI",V});
        };
        Info("bytePosition", Pos);
        Info("selectionStart",E->send(SCI_GETSELECTIONSTART));
        Info("selectionEnd",E->send(SCI_GETSELECTIONEND));
        Info("caretX",E->send(SCI_POINTXFROMPOSITION,0,Pos));
        Info("caretY",E->send(SCI_POINTYFROMPOSITION,0,Pos));
        Info("nextPosition",E->send(SCI_POSITIONAFTER,Pos));
        Info("previousPosition",E->send(SCI_POSITIONBEFORE,Pos));
        Info("markerMask",E->send(SCI_MARKERGET,E->send(SCI_LINEFROMPOSITION,Pos)));
        Info("anchor", E->send(SCI_GETANCHOR));
        Info("line", E->send(SCI_LINEFROMPOSITION, Pos) + 1);
        Info("column", E->send(SCI_GETCOLUMN, Pos) + 1);
        Info("selectionBytes", E->send(SCI_GETSELECTIONEND) - E->send(SCI_GETSELECTIONSTART));
        Info("codePage", E->send(SCI_GETCODEPAGE));
        Info("styleId", Style);
        Info("readOnly", E->send(SCI_GETREADONLY));
        Info("lineCount", E->send(SCI_GETLINECOUNT));
        Info("firstVisibleLine", E->send(SCI_GETFIRSTVISIBLELINE));
        Info("zoom", E->send(SCI_GETZOOM));
        Info("linesOnScreen", E->send(SCI_LINESONSCREEN));
        Info("xOffset", E->send(SCI_GETXOFFSET));
        Info("foldLevel", E->send(SCI_GETFOLDLEVEL,E->send(SCI_LINEFROMPOSITION,Pos)));
        Info("selections", E->send(SCI_GETSELECTIONS));
        Info("lexer", E->send(SCI_GETLEXER));
        const auto Add = [&](QString Key, int Get, int Set, int Min, int Max, int Index = -1, bool Color = false) {
            const auto V = int(E->send(Get, std::max(Index, 0)));
            const auto Value = Color ? QVariant(sciColor(V)) : QVariant(V);
            Out.append(Field{"Scintilla · 표시", Key, QString("SCI %1 / %2").arg(Get).arg(Set), Value,
                [=](const QVariant& Next) {
                    const auto N = Color ? sptr_t(sciRgb(Next.value<QColor>())) : sptr_t(Next.toInt());
                    if (Index < 0) E->send(Set,N);
                    else E->send(Set,Index,N);
                    return true;
                },Min,Max});
        };
        Add("caretStyle",SCI_GETCARETSTYLE,SCI_SETCARETSTYLE,0,2);
        Out.last().choices_={"숨김","선","블록"};
        Add("wrapIndentMode",SCI_GETWRAPINDENTMODE,SCI_SETWRAPINDENTMODE,0,3);
        Out.last().choices_={"고정","동일","들여쓰기","깊은 들여쓰기"};
        Add("wrapVisualFlags",SCI_GETWRAPVISUALFLAGS,SCI_SETWRAPVISUALFLAGS,0,7);
        Add("caretWidth",SCI_GETCARETWIDTH,SCI_SETCARETWIDTH,1,4);
        Add("caretFore",SCI_GETCARETFORE,SCI_SETCARETFORE,0,0,-1,true);
        Add("extraAscent",SCI_GETEXTRAASCENT,SCI_SETEXTRAASCENT,0,20);
        Add("extraDescent",SCI_GETEXTRADESCENT,SCI_SETEXTRADESCENT,0,20);
        Add("tabWidth",SCI_GETTABWIDTH,SCI_SETTABWIDTH,1,16);
        Add("wrapMode",SCI_GETWRAPMODE,SCI_SETWRAPMODE,0,3);
        Out.last().choices_={"없음","단어","문자","공백"};
        Add("whitespace",SCI_GETVIEWWS,SCI_SETVIEWWS,0,3);
        Add("viewEol",SCI_GETVIEWEOL,SCI_SETVIEWEOL,0,1);
        for (int I=0; I<E->send(SCI_GETMARGINS) && I<16; ++I) {
            Add(QString("margin[%1].width").arg(I),SCI_GETMARGINWIDTHN,SCI_SETMARGINWIDTHN,0,150,I);
            Info(QString("margin[%1].mask").arg(I),E->send(SCI_GETMARGINMASKN,I));
            Info(QString("margin[%1].type").arg(I),E->send(SCI_GETMARGINTYPEN,I));
        }
        // Include the style index in the undo key. A moved caret must never
        // apply a previous change to the style under the new position.
        for (int I : {Requested >= 0 ? Requested : int(Style), int(STYLE_DEFAULT)}) {
            const auto Prefix=QString("style[%1].").arg(I);
            const auto Length=E->send(SCI_STYLEGETFONT,I,0);
            if (Length>0 && Length<1024) {
                QByteArray Family(Length+1,0);
                E->send(SCI_STYLEGETFONT,I,reinterpret_cast<sptr_t>(Family.data()));
                Out.append(Field{"Scintilla · 표시",Prefix+"font","SCI_STYLEGETFONT",QString::fromUtf8(Family.constData()),
                    [E,I](const QVariant& Next) {
                        const auto Face=Next.toString().toUtf8();
                        if (Face.isEmpty() || Face.size()>255 || Face.contains(char(0))) return false;
                        E->sends(SCI_STYLESETFONT,I,Face.constData());
                        return true;
                    }});
            }
            Add(Prefix+"fore",SCI_STYLEGETFORE,SCI_STYLESETFORE,0,0,I,true);
            Add(Prefix+"back",SCI_STYLEGETBACK,SCI_STYLESETBACK,0,0,I,true);
            Add(Prefix+"bold",SCI_STYLEGETBOLD,SCI_STYLESETBOLD,0,1,I);
            Add(Prefix+"italic",SCI_STYLEGETITALIC,SCI_STYLESETITALIC,0,1,I);
            Add(Prefix+"size100pt",SCI_STYLEGETSIZEFRACTIONAL,SCI_STYLESETSIZEFRACTIONAL,500,7200,I);
            if (I==STYLE_DEFAULT) break;
        }
        const bool Compare=QCoreApplication::applicationFilePath().endsWith("HyperCompare.exe",Qt::CaseInsensitive);
        for (int I=0;I<=INDIC_MAX;++I) {
            const auto Prefix=QString("indicator[%1].").arg(I);
            const auto Value=E->send(SCI_INDICATORVALUEAT,I,Pos);
            if (!Value && !(Compare && I>=20 && I<=26) && I!=E->send(SCI_GETINDICATORCURRENT)) continue;
            Info(Prefix+"start",E->send(SCI_INDICATORSTART,I,Pos));
            Info(Prefix+"end",E->send(SCI_INDICATOREND,I,Pos));
            Add(Prefix+"fore",SCI_INDICGETFORE,SCI_INDICSETFORE,0,0,I,true);
            Add(Prefix+"alpha",SCI_INDICGETALPHA,SCI_INDICSETALPHA,0,255,I);
            Add(Prefix+"outline",SCI_INDICGETOUTLINEALPHA,SCI_INDICSETOUTLINEALPHA,0,255,I);
            Add(Prefix+"style",SCI_INDICGETSTYLE,SCI_INDICSETSTYLE,0,22,I);
            Add(Prefix+"under",SCI_INDICGETUNDER,SCI_INDICSETUNDER,0,1,I);
        }
        for (auto Pair : {std::pair{SC_ELEMENT_CARET_LINE_BACK,"currentLine"},std::pair{SC_ELEMENT_SELECTION_BACK,"selection"}}) {
            const auto Element = Pair.first;
            const bool Explicit = E->send(SCI_GETELEMENTISSET,Element);
            const auto Raw = quint32(E->send(SCI_GETELEMENTCOLOUR,Element));
            auto C = sciColor(Raw);
            C.setAlpha(Raw >> 24);
            Out.append(Field{"Scintilla · 강조",QString::fromLatin1(Pair.second),Explicit?"직접 지정":"기본값",
                Explicit ? QVariant(C) : QVariant(QColor()), [=](const QVariant& Next) {
                    const auto V = Next.value<QColor>();
                    if (V.isValid()) E->send(SCI_SETELEMENTCOLOUR,Element,sciRgb(V) | (quint32(V.alpha())<<24));
                    else E->send(SCI_RESETELEMENTCOLOUR,Element);
                    return true;
                }});
        }
    }

    static QString label(QObject* O)
    {
        return O->objectName().isEmpty() ? QString::fromLatin1(O->metaObject()->className()) : O->objectName().left(100);
    }

    static void fontInfo(Fields& Out, QWidget* W)
    {
        const auto Font = W->font();
        const auto* Owner = W;
        QStringList Route;
        while (Owner) {
            Route.prepend(label(const_cast<QWidget*>(Owner)));
            if (Owner->testAttribute(Qt::WA_SetFont) || Owner->isWindow()) break;
            Owner = Owner->parentWidget();
        }
        const bool Menu = qobject_cast<QMenu*>(W) || qobject_cast<QMenuBar*>(W);
        const bool Local = Owner && Owner->testAttribute(Qt::WA_SetFont);
        QString Role=Owner ? Owner->property("hc.inspector.fontRole").toString() : QString();
        if (editor(W)) Role="고정폭 · general/monoFontFamily · STYLE_DEFAULT";
        if (Role.isEmpty() && Menu) Role="메뉴 · appearance/fonts/menu";
        if (Role.isEmpty() && !Local) Role="대화상자 · QApplication 기본값";
        if (Role.isEmpty()) Role="별도 지정 · 분류 미확인";
        const auto Origin=Local ? (Owner==W ? "직접 지정" : "부모에서 상속") : "클래스 기본값";
        Out.append(Field{"글꼴","font.role","제품 글꼴",Role});
        Out.append(Field{"글꼴","font.source",Origin,Route.join(" → ")});
        Out.append(Field{"글꼴","font.resolveMask","QFont",QString::number(Font.resolveMask(),16)});
        Out.append(Field{"글꼴","font.family","QFontInfo",QFontInfo(Font).family()});
        Out.append(Field{"글꼴","font.pixels","DPI "+QString::number(W->logicalDpiY()),QFontInfo(Font).pixelSize()});
        for (auto Pair:{std::pair{"family",int(QFont::FamilyResolved|QFont::FamiliesResolved)},
            std::pair{"size",int(QFont::SizeResolved)},std::pair{"weight",int(QFont::WeightResolved)}}) {
            auto* P=W;
            while (P && !(P->testAttribute(Qt::WA_SetFont) && (P->font().resolveMask()&Pair.second))) {
                if (P->isWindow()) {P=nullptr;break;}
                P=P->parentWidget();
            }
            Out.append(Field{"글꼴",QString("origin.")+Pair.first,"resolveMask 기준",P?label(P):"QApplication / class"});
        }
        if (!editor(W)) {
            Out.append(Field{"글꼴","font.preview",Role,Font,[W](const QVariant& New) {
                W->setFont(New.value<QFont>()); return true;
            }});
        }
    }

    static void modelValues(Fields& Out,const QString& Group,QModelIndex Index,int Level,bool Content)
    {
        const auto Name=QString::fromLatin1(Index.model()->metaObject()->className());
        const auto Prefix=QString("index[%1]").arg(Level);
        Out.append(Field{Group,Prefix,Name,QString("%1, %2").arg(Index.row()).arg(Index.column())});
        if (!Content) {
            Out.append(Field{Group,Prefix+".DisplayRole",Name,QStringLiteral("문구 비공개")});
            return;
        }
        const auto Header=Index.model()->headerData(Index.column(),Qt::Horizontal,Qt::DisplayRole).toString();
        if (!Header.isEmpty()) Out.append(Field{Group,Prefix+".column",Name,Header});
        for (auto Role:{Qt::DisplayRole,Qt::EditRole}) {
            const auto Value=Index.data(Role);
            const auto Key=Prefix+(Role==Qt::DisplayRole?".DisplayRole":".EditRole");
            const auto Source=Value.isValid()?Name+" · "+QString::fromLatin1(Value.typeName()):Name;
            Out.append(Field{Group,Key,Source,Value.isValid()?Value:QVariant(QStringLiteral("Invalid"))});
        }
    }

    Fields Describe(QObject* Object, bool Content)
    {
        Fields Out;
        auto* W = qobject_cast<QWidget*>(Object);
        if (!Object || Sensitive(W)) return Out;
        const auto* Meta = Object->metaObject();
        const auto Button = qobject_cast<QAbstractButton*>(Object);
        const auto Label = qobject_cast<QLabel*>(Object);
        if (W) {
            fontInfo(Out,W);
            if (auto* E = editor(W)) scintilla(Out,E);
            if (Content && W->styleSheet().size()<=2048 && !W->styleSheet().contains("url",Qt::CaseInsensitive) && !W->styleSheet().contains("qproperty",Qt::CaseInsensitive)) {
                Out.append(Field{"QSS","styleSheet","선택 위젯",W->styleSheet(),[W](QVariant V){
                    const auto Sheet=V.toString();
                    if (Sheet.contains("url",Qt::CaseInsensitive) || Sheet.contains("qproperty",Qt::CaseInsensitive) ||
                        Sheet.contains('@') || Sheet.contains('\\')) return false;
                    W->setStyleSheet(Sheet);return true;
                }});
            }
            if (auto* Parent=W->parentWidget();Parent && Parent->layout()) {
                auto* L=Parent->layout();
                for (int I=0;I<qMin(64,L->count());++I) {
                    auto* Sibling=L->itemAt(I)->widget();
                    if (!Sibling || Sensitive(Sibling)) continue;
                    auto* Box=qobject_cast<QBoxLayout*>(L);
                    const auto Policy=Sibling->sizePolicy();
                    const auto Details=QString("policy %1/%2 · stretch %3 · min %4 · max %5").arg(int(Policy.horizontalPolicy()))
                        .arg(int(Policy.verticalPolicy())).arg(Box?Box->stretch(I):-1).arg(Display(Sibling->minimumSize()),Display(Sibling->maximumSize()));
                    Out.append(Field{"Layout · Siblings",QString("[%1] ").arg(I)+label(Sibling),Details,Sibling->sizeHint()});
                }
            }
            for (auto Role:{QPalette::Window,QPalette::WindowText,QPalette::Base,QPalette::Text,QPalette::Highlight,QPalette::Button}) {
                const auto Key=QString("palette.")+QMetaEnum::fromType<QPalette::ColorRole>().valueToKey(Role);
                Out.append(Field{"QSS · Palette",Key,W->style()->metaObject()->className(),W->palette().color(QPalette::Active,Role),
                    [W,Role](QVariant Value){
                        auto P=W->palette();P.setColor(QPalette::Active,Role,Value.value<QColor>());W->setPalette(P);return true;
                    }});
            }
            if (auto* Layout = W->layout()) {
                const auto M = Layout->contentsMargins();
                Out.append(Field{"Layout","contentsMargins",label(Layout),QString("%1, %2, %3, %4").arg(M.left()).arg(M.top()).arg(M.right()).arg(M.bottom())});
                Out.append(Field{"Layout","spacing",label(Layout),Layout->spacing(),[Layout](QVariant V){
                    Layout->setSpacing(V.toInt());return true;
                },-1,128});
                for(int I=0; I<std::min(32,Layout->count()); ++I) {
                    auto* Item = Layout->itemAt(I);
                    if (!Item) continue;
                    const auto* Box = qobject_cast<QBoxLayout*>(Layout);
                    const QString Name = Item->widget()?label(Item->widget()):"Layout / Spacer";
                    Out.append(Field{"Layout",QString("item[%1] ").arg(I)+Name,Box?"stretch "+QString::number(Box->stretch(I)):"",Item->geometry()});
                }
            }
            for (auto* P = W; Content && P; P=P->parentWidget())
                if (!P->styleSheet().isEmpty()) Out.append(Field{"QSS",label(P),"선언",P->styleSheet().left(2048)});
            if (Content && !qApp->styleSheet().isEmpty()) Out.append(Field{"QSS","QApplication","선언",qApp->styleSheet().left(2048)});
            if (auto* View = qobject_cast<QAbstractItemView*>(W)) {
                auto Index=View->currentIndex();
                for (int I=0; Index.isValid() && I<12; ++I) {
                    const auto* Model = Index.model();
                    modelValues(Out,"Model",Index,I,Content);
                    if (Content && I==0) for (int Role : {Qt::FontRole,Qt::ForegroundRole,Qt::TextAlignmentRole})
                        Out.append(Field{"Model",QString("role[%1]").arg(Role),"현재 셀",Index.data(Role)});
                    auto* Proxy=qobject_cast<const QAbstractProxyModel*>(Model);
                    if (!Proxy) break;
                    Index=Proxy->mapToSource(Index);
                }
            }
            if (auto* Grid=GridAdapter::Find(W)) {
                const auto Add=[&](const QVariantMap& Map,QString Source){
                    for(auto It=Map.begin();It!=Map.end();++It)
                        Out.append(Field{"Grid",It.key(),Source,It.value()});
                };
                Add(Grid->snapshot_(),"Qtitan");
                const auto Group=[&](QString Tab,const QVariantMap& Map,QString Source){
                    for (auto It=Map.cbegin();It!=Map.cend();++It)
                        Out.append(Field{"Grid · "+Tab,It.key(),Source,It.value()});
                };
                if (!Grid->hadPick_ || Grid->picked_.isValid()) Group("Paint",Grid->last_,"최종 그리기");
                else Group("모델",{{"selection","다시 선택하세요"}},"모델 재설정 또는 행 삭제");
                Group("일반",{{"scope",QStringList{"Widget","View","Row","Column","Cell","Delegate","Paint Region"}.value(Grid->scope_)}},"선택 범위");
                if (Grid->appearance_) Group("Delegate",Grid->appearance_(),"HC");
                if (Grid->cells_ && W->isVisible()) {
                    QSet<QPersistentModelIndex> Visible;
                    for (const auto& Cell:Grid->cells_(W->window()))
                        if (Cell.first.intersects(W->window()->rect())) Visible.insert(QModelIndex(Cell.second).siblingAtColumn(0));
                    Group("행",{{"visibleRows",int(Visible.size())}},"viewport");
                }
                for (auto It=Grid->controls_.cbegin();It!=Grid->controls_.cend();++It) {
                    const auto C=It.value();
                    Field F{"Grid · "+C.group_,"grid.view."+It.key(),C.write_?"View":"읽기 전용",C.read_(),{},C.min_,C.max_,C.choices_};
                    if (C.write_) F.set_=[C](QVariant V){
                        const auto Before=C.read_();
                        C.write_(V);
                        if (C.read_()==V) return true;
                        C.write_(Before);
                        return false;
                    };
                    Out.append(F);
                }
                for (auto It=Grid->counters_.cbegin();It!=Grid->counters_.cend();++It) {
                    const auto& C=It.value();
                    const double Seconds=qMax(0.001,(Grid->measuring_?Grid->elapsed_.elapsed():Grid->duration_)/1000.);
                    Group("성능",{{It.key(),QString("%1/s · %2 µs · %3 µs · %4 ms (%5)")
                        .arg(C.calls_/Seconds,0,'f',1).arg(C.totalNs_/1000./C.calls_,0,'f',2).arg(C.maxNs_/1000.,0,'f',2)
                        .arg(C.totalNs_/1e6,0,'f',2).arg(C.calls_)}},"초당 · 평균 · 최대 · 누적 (호출)");
                }
                const auto& Pick=Grid->picked_;
                if (Grid->hit_) {
                    Out.append(Field{"Grid","pickedCell","모델 행, 열",Pick.isValid() ?
                        QString("%1, %2").arg(Pick.row()).arg(Pick.column()) : QStringLiteral("요소 선택으로 셀 클릭")});
                    if (Pick.isValid()) {
                        QModelIndex Source=Pick;
                        int Level=0;
                        do {
                            modelValues(Out,"Grid · 모델",Source,Level++,Content);
                            auto* Proxy=qobject_cast<const QAbstractProxyModel*>(Source.model());
                            if (!Proxy) break;
                            Source=Proxy->mapToSource(Source);
                        } while (Source.isValid() && Level<16);
                        if (Grid->roles_) Group("Model Roles",Grid->roles_(Pick),"HC 원본");
                        Group("Model Roles",{{"ForegroundRole",Pick.data(Qt::ForegroundRole)},{"BackgroundRole",Pick.data(Qt::BackgroundRole)},
                            {"TextAlignmentRole",Pick.data(Qt::TextAlignmentRole)},{"FontRole",Pick.data(Qt::FontRole)}},"Qt 원본");
                        if (Content) {
                            const auto Icon=qvariant_cast<QIcon>(Pick.data(Qt::DecorationRole));
                            if (!Icon.isNull()) {
                                QByteArray Data;
                                QBuffer B(&Data);B.open(QIODevice::WriteOnly);
                                Icon.pixmap(32,32).save(&B,"PNG");
                                Group("Model Roles",{{"DecorationRole","png:"+QString::fromLatin1(Data.toBase64())}},"Qt 원본");
                            }
                            Group("Model Roles",{{"DisplayRole",Pick.data()}},"Qt 원본");
                        }
                        Out.append(Field{"Grid","fontRole","Qt::FontRole",Pick.data(Qt::FontRole)});
                        if (Content) Out.append(Field{"Grid","displayRole","Qt::DisplayRole",Pick.data(Qt::DisplayRole)});
                    }
                }
                Out.append(Field{"Grid","grid.alternatingRowColors","View options",Grid->alternating_(),[Grid](const QVariant& Next){
                    Grid->setAlternating_(Next.toBool());
                    return true;
                }});
                for (auto It=Grid->options_.cbegin();It!=Grid->options_.cend();++It) {
                    const auto Key=It.key();
                    if (Key=="display" && !Content) continue;
                    const bool Index=Key=="row" || Key=="column";
                    const auto Hint=Index ? "-1 전체 · 모델 인덱스" : Key=="enabled" ? "그리기 미리보기" :
                        Key=="pickedOnly" ? "클릭한 셀만 적용" : Key=="iconSize" ? "0 기본값" : Key=="display" ? "이름 열 전용" : "화면 전용";
                    QString Tab="Delegate";
                    QStringList Choices;
                    if (QStringList{"margin","iconSize","iconGap","alignment","vertical","elide"}.contains(Key)) Tab="Geometry";
                    if (Key.startsWith("show") || Key.startsWith("draw") || Key.startsWith("apply")) Tab="Paint";
                    if (QStringList{"playing","marked","cut","active","readOnly","hidden","focus"}.contains(Key))
                        Choices={"원본","끄기","켜기"};
                    if (Key=="playing") Choices.append("일시정지");
                    if (!Choices.isEmpty() || QStringList{"depth","font","overrideFont","foreground","background","display","hover"}.contains(Key)) Tab="Model Roles";
                    if (Key=="alignment") Choices={"원본","왼쪽","가운데","오른쪽"};
                    if (Key=="vertical") Choices={"원본","위","가운데","아래"};
                    if (Key=="elide") Choices={"원본","앞 생략","중간 생략","뒤 생략","생략 안 함"};
                    Out.append(Field{"Grid · "+Tab,"grid."+Key,Hint,It.value(),[Grid,Key](const QVariant& Next) {
                        Grid->Set(Key,Next);
                        auto* Owner=static_cast<QWidget*>(Grid->parent());
                        Owner->update();
                        for(auto* Child : Owner->findChildren<QWidget*>()) Child->update();
                        return true;
                    },Index || Key=="depth"?-1:0,Index?10000000:Choices.isEmpty()?48:int(Choices.size()-1),Choices});
                }
            }
        }
        for (int I=0; I<Meta->propertyCount(); ++I) {
            const auto P = Meta->property(I);
            const QByteArray Name=P.name();
            const QString Key=QString::fromLatin1(Name);
            // Never materialise document content, native pointers or opaque application types.
            const auto Type = P.metaType().id();
            const bool Safe = P.isEnumType() || Type==QMetaType::Bool || Type==QMetaType::Int || Type==QMetaType::UInt ||
                Type==QMetaType::Double || Type==QMetaType::QSize || Type==QMetaType::QRect || Type==QMetaType::QPoint ||
                Type==QMetaType::QColor || Type==QMetaType::QFont || Name=="objectName" ||
                (Content && ((Name=="text" && (Button || Label || qobject_cast<QAction*>(Object))) ||
                    Name=="windowTitle" || Name=="toolTip" || Name=="statusTip" || Name=="styleSheet"));
            const auto Read = Safe && P.isReadable();
            QVariant V = Read ? P.read(Object) : QVariant(QStringLiteral("—"));
            if (P.isEnumType() && Read) V=QString::fromLatin1(P.enumerator().valueToKeys(V.toInt()));
            Field F{QString::fromLatin1(P.enclosingMetaObject()->className()),Key,QString::fromLatin1(P.typeName()),V};
            if (Name=="styleSheet" && Content && W && W->styleSheet().size()<=2048 &&
                !W->styleSheet().contains("url",Qt::CaseInsensitive) && !W->styleSheet().contains("qproperty",Qt::CaseInsensitive)) continue;
            if (!Read) F.source_+=Safe?" · 읽기 불가":" · 비공개 / 미지원";
            if (Read && P.isWritable() && ((Name=="text" && (Button || qobject_cast<QAction*>(Object) || (Label && (Label->textFormat()==Qt::PlainText || (Label->textFormat()==Qt::AutoText && !Qt::mightBeRichText(Label->text())))))) ||
                (Name=="windowTitle" && qobject_cast<QDialog*>(Object)) || (Name=="toolTip" && W)) &&
                V.toString().size()<=2048) {
                F.set_=[Object,P](const QVariant& Next){return P.write(Object,Next);};
                Out.prepend(F);
            } else Out.append(F);
        }
        for(const auto& Name : Object->dynamicPropertyNames()) {
            if (Name.startsWith("hc.inspector.") || Name.startsWith("_q_")) continue;
            const auto V=Object->property(Name);
            if (Content && Name.startsWith("preview_") && (V.typeId()==QMetaType::Int || V.typeId()==QMetaType::Bool || V.typeId()==QMetaType::QString)) {
                Out.append(Field{"Dynamic","dynamic."+QString::fromUtf8(Name),"임시 속성",V,[Object,Name](QVariant Next){
                    Object->setProperty(Name,Next);
                    return Object->property(Name)==Next;
                },-1000000,1000000});
                continue;
            }
            Out.append(Field{"Dynamic",QString::fromUtf8(Name),"읽기 전용",
                (V.typeId()==QMetaType::Int || V.typeId()==QMetaType::Bool)?V:QVariant(QStringLiteral("—"))});
        }
        return Out;
    }

    static std::optional<Field> writable(QObject* Target, const QString& Key, bool Content)
    {
        if (!Target || Sensitive(qobject_cast<QWidget*>(Target))) return {};
        Fields Values;
        if (Key.startsWith("style[") && editor(Target)) {
            bool Ok = false;
            const int Style=Key.section('[',1).section(']',0,0).toInt(&Ok);
            if (!Ok || Style<0 || Style>255) return {};
            scintilla(Values,editor(Target),Style);
        } else Values=Describe(Target,Content);
        for (auto& F : Values) if (F.name_==Key && F.set_) return F;
        return {};
    }

    static qintptr document(QObject* Target)
    {
        auto* E = editor(Target);
        return E ? E->send(SCI_GETDOCPOINTER) : 0;
    }

    bool Changes::Dynamic(QObject* Target,QString Name,QVariant Value,QVariant Expected)
    {
        static const QRegularExpression Allowed("^preview_[a-zA-Z0-9_]{1,48}$");
        if (!Target || Sensitive(qobject_cast<QWidget*>(Target)) || history_.size()>=64 || !Allowed.match(Name).hasMatch()) return false;
        const auto Key=Name.toLatin1();
        if (Target->metaObject()->indexOfProperty(Key)>=0 || Target->property(Key)!=Expected || Value==Expected) return false;
        for (const auto& V:{Expected,Value})
            if (V.isValid() && ((V.typeId()!=QMetaType::Int && V.typeId()!=QMetaType::Bool && V.typeId()!=QMetaType::QString) || V.toString().size()>2048)) return false;
        Item Entry{Target,"dynamic."+Name,Expected,Value,document(Target)};
        if (!apply(Entry,true)) return false;
        history_.append(Entry);undone_.clear();return true;
    }

    bool Changes::Replay(const QJsonArray& Rows,const QList<QPointer<QObject>>& Candidates)
    {
        if (Rows.isEmpty() || Rows.size()+history_.size()>64) return false;
        const auto Start=history_.size();
        const auto Previous=undone_;
        static int Sequence=0;
        const int Batch=++Sequence;
        for (const auto& V:Rows) {
            const auto Row=V.toObject();
            const auto Name=Row["object"].toString(),Key=Row["property"].toString();
            QPointer<QObject> Target;
            for (auto O:Candidates) {
                if (!O || Name.isEmpty() || O->objectName()!=Name || Row["class"].toString()!=O->metaObject()->className()) continue;
                if (Target) {Target.clear();break;}
                Target=O;
            }
            bool Done=false;
            if (Target && Key.startsWith("dynamic.preview_") && Row.contains("dynamicBefore")) {
                auto Decode=[](QJsonValue Value) -> QVariant {
                    if (Value.isDouble()) return Value.toInt();
                    if (Value.isString() || Value.isBool()) return Value.toVariant();
                    return {};
                };
                Done=Dynamic(Target,Key.mid(8),Decode(Row["dynamicAfter"]),Decode(Row["dynamicBefore"]));
            } else if (Target && !Key.startsWith("grid.") && !Key.startsWith("style[")) {
                const auto F=writable(Target,Key,true);
                if (F && Row["type"].toString()==F->value_.typeName() && Row["before"].isString() && Row["after"].isString())
                    Done=Set(Target,Key,Row["before"].toString(),Row["after"].toString(),true);
            }
            if (!Done) {
                while (history_.size()>Start && apply(history_.last(),false)) history_.removeLast();
                if (history_.size()==Start) undone_=Previous;
                return false;
            }
            history_.last().batch_=Batch;
        }
        return true;
    }

    bool Changes::Set(QObject* Target, const QString& Key, const QString& Expected, const QString& Text, bool Content)
    {
        if (!Target || Text.size()>2048 || history_.size()>=64) return false;
        if (Key.startsWith("grid.")) {
            auto* Grid=GridAdapter::Find(qobject_cast<QWidget*>(Target));
            if (!Grid) return false;
            Target=Grid->parent();
        }
        const auto F=writable(Target,Key,Content);
        if (!F || Display(F->value_)!=Expected) return false;
        QVariant Next=Text;
        switch(F->value_.typeId()) {
        case QMetaType::Bool:
            if (Text!="true" && Text!="false") return false;
            Next=(Text=="true"); break;
        case QMetaType::Int: {
            bool Ok=false;
            const auto V=Text.toInt(&Ok);
            if (!Ok || V<F->min_ || V>F->max_) return false;
            Next=V;break;
        }
        case QMetaType::QColor:
            if (!QColor::isValidColorName(Text)) return false;
            Next=QColor(Text);break;
        case QMetaType::QFont: {
            auto Font=F->value_.value<QFont>();
            if(!Font.fromString(Text)) return false;
            Next=Font; break;
        }
        case QMetaType::QString:
            if (auto* Label=qobject_cast<QLabel*>(Target); Label && Key=="text" &&
                Label->textFormat()==Qt::AutoText && Qt::mightBeRichText(Text)) return false;
            break;
        default:return false;
        }
        Item Entry{Target,Key,F->value_,Next,document(Target)};
        if (Key=="font.preview" && !static_cast<QWidget*>(Target)->testAttribute(Qt::WA_SetFont)) Entry.inherit_=true;
        if (Key.startsWith("palette.")) Entry.palette_=static_cast<QWidget*>(Target)->palette();
        if (!F->set_(Next) || !Entry.target_) return false;
        const auto Read=writable(Entry.target_,Key,Content);
        if (!Read) return false;
        Entry.after_=Read->value_;
        history_.append(Entry); undone_.clear(); return true;
    }

    bool Changes::apply(Item& Entry, bool Forward)
    {
        const auto Target=Entry.target_;
        if (!Target || document(Target)!=Entry.document_) return false;
        if (Entry.key_.startsWith("dynamic.")) {
            const auto Name=Entry.key_.mid(8).toLatin1();
            if (Target->property(Name)!=(Forward?Entry.before_:Entry.after_)) return false;
            const auto V=Forward?Entry.after_:Entry.before_;
            Target->setProperty(Name,V);
            if (auto* W=qobject_cast<QWidget*>(Target.data())) W->update();
            return Target && Target->property(Name)==V;
        }
        const auto F=writable(Target,Entry.key_,true);
        if (!F || F->value_!=(Forward ? Entry.before_ : Entry.after_)) return false;
        const auto V=Forward ? Entry.after_ : (Entry.inherit_ ? QVariant(QFont()) : Entry.before_);
        if (!Forward && Entry.palette_) {
            auto* W=qobject_cast<QWidget*>(Target.data());
            if (!W) return false;
            auto P=W->palette();
            const auto Role=QPalette::ColorRole(QMetaEnum::fromType<QPalette::ColorRole>().keyToValue(Entry.key_.mid(8).toLatin1()));
            P.setBrush(QPalette::Active,Role,Entry.palette_->brush(QPalette::Active,Role));
            QPalette Mask;
            Mask.setResolveMask(0);
            Mask.setColor(QPalette::Active,Role,Qt::black);
            const auto Bit=Mask.resolveMask();
            P.setResolveMask((P.resolveMask()&~Bit)|(Entry.palette_->resolveMask()&Bit));
            W->setPalette(P);
            return true;
        }
        return F->set_(V);
    }

    bool Changes::Undo()
    {
        if (history_.isEmpty()) return false;
        const int Batch=history_.last().batch_;
        do {
            if (!apply(history_.last(),false)) return false;
            undone_.append(history_.takeLast());
        } while (Batch && !history_.isEmpty() && history_.last().batch_==Batch);
        return true;
    }
    bool Changes::Redo()
    {
        if (undone_.isEmpty()) return false;
        const int Batch=undone_.last().batch_;
        do {
            if (!apply(undone_.last(),true)) return false;
            history_.append(undone_.takeLast());
        } while (Batch && !undone_.isEmpty() && undone_.last().batch_==Batch);
        return true;
    }
    bool Changes::Reset(QObject* Target,const QString& Key)
    {
        if (Key.startsWith("grid.")) {
            auto* Grid=GridAdapter::Find(qobject_cast<QWidget*>(Target));
            if (!Grid) return false;
            Target=Grid->parent();
        }
        bool Found=false;
        for (auto I=history_.size(); I>0; --I) {
            auto& Entry=history_[I-1];
            if (Entry.target_!=Target || Entry.key_!=Key) continue;
            if (!apply(Entry,false)) return false;
            history_.removeAt(I-1);
            undone_.clear();
            Found=true;
        }
        return Found;
    }

    int Changes::Restore()
    {
        int Failures=0;
        for (auto I=history_.size();I>0;--I) {
            auto& Entry=history_[I-1];
            if (Entry.target_ && !apply(Entry,false)) ++Failures;
            else history_.removeAt(I-1);
        }
        undone_.clear(); return Failures;
    }
    QJsonArray Changes::List(bool Content) const
    {
        QJsonArray Items;
        for (const auto& E : history_) {
            if (!E.target_) continue;
            QJsonObject Row{{"object",label(E.target_)},{"class",E.target_->metaObject()->className()},
                {"property",E.key_},{"type",E.after_.isValid()?QString::fromLatin1(E.after_.typeName()):QStringLiteral("removed")},{"before",Content?Display(E.before_):QString()},{"after",Content?Display(E.after_):QString()}};
            if (Content && E.key_.startsWith("dynamic.")) {
                Row["dynamicBefore"]=QJsonValue::fromVariant(E.before_);
                Row["dynamicAfter"]=QJsonValue::fromVariant(E.after_);
            }
            Items.append(Row);
        }
        return Items;
    }
}
