#include "stdafx.h"
#include "luaLanguageService.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/tag/fieldPresentation.hpp"
/// 공통 라이브러리
#include "commonLibs/scripting/luaRuntime.hpp"
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSet>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcLuaLanguage,"hc.script.language")

namespace hc::automation
{
    namespace
    {
        QString q(std::string_view S) { return QString::fromUtf8(S.data(),qsizetype(S.size())); }

        // Preserve UTF-16 offsets when ignoring strings and Lua long comments.
        QString code(QString Text)
        {
            static const QRegularExpression Hidden(R"rx(--\[(=*)\[[\s\S]*?(?:\]\1\]|\z)|--[^\n]*|\[(=*)\[[\s\S]*?(?:\]\2\]|\z)|"(?:\\.|[^"\\\n])*(?:"|(?=\n|\z))|'(?:\\.|[^'\\\n])*(?:'|(?=\n|\z)))rx");
            const auto Original=Text;
            for (const auto& M : Hidden.globalMatch(Original))
                for (auto I=M.capturedStart(); I<M.capturedEnd(); ++I) if (Text[I]!='\n') Text[I]=' ';
            return Text;
        }
        QString fieldOwner(const QString& Owner, const QString& Source)
        {
            if (Owner=="t." && Source.contains(QRegularExpression("\\blocal\\s+t\\s*=\\s*\\w+\\.tag\\b"))) return "tag.";
            if (Owner.endsWith(".tag.")) return "tag.";
            if (Owner.endsWith(".photo.")) return "tag.photo.";
            if (Owner.endsWith(".video.")) return "tag.video.";
            return {};
        }
        bool word(QChar C) { return C.isLetterOrNumber() || C=='_' || C=='.' || C==':'; }
    }

    GeneratedState LuaLanguageService::Generated(const QString& Source)
    {
        static const QRegularExpression Header("^-- hc-generated sha256=([0-9a-fA-F]{64})\\r?\\n");
        const auto M=Header.match(Source);
        if (!M.hasMatch()) return GeneratedState::Ordinary;
        auto Body=Source.mid(M.capturedEnd()).replace("\r\n","\n").toUtf8();
        const auto Expected=M.captured(1).toLower().toLatin1();
        auto Matches=[&]{return QCryptographicHash::hash(Body,QCryptographicHash::Sha256).toHex()==Expected;};
        if (Matches()) return GeneratedState::Generated;
        while (Body.endsWith('\n')) Body.chop(1);
        if (Matches()) return GeneratedState::Generated;
        Body.append('\n');
        return Matches()
            ? GeneratedState::Generated : GeneratedState::Modified;
    }

    QString LuaLanguageService::Signature(const script::ApiEntry& Api)
    {
        return q(Api.name_)+"("+q(Api.params_)+")";
    }

    QString LuaLanguageService::Help(const script::ApiEntry& Api)
    {
        const auto Mode=Api.mode_=="manual" ? QCoreApplication::translate("LuaLanguageService","수동 전용") :
            Api.mode_=="rule" ? QCoreApplication::translate("LuaLanguageService","규칙 모드 전용") : QCoreApplication::translate("LuaLanguageService","수동 · 규칙 모드");
        return q(Api.description_)+" · "+Mode+"\n\n"+QCoreApplication::translate("LuaLanguageService","매개변수")+"\n"+
            q(Api.arguments_).replace(" / ","\n")+"\n\n"+QCoreApplication::translate("LuaLanguageService","반환")+"\n"+q(Api.result_)+"\n\n"+
            QCoreApplication::translate("LuaLanguageService","예제")+"\n"+q(Api.example_);
    }

    const script::ApiEntry* LuaLanguageService::Find(const QString& Name) const
    {
        auto Lookup=Name;
        if (Lookup.startsWith("hc.jobs.")) Lookup.replace(0,8,"hc.job.");
        for (const auto& Api : entries_) if (q(Api.name_)==Lookup) return &Api;
        return nullptr;
    }

    QList<Problem> LuaLanguageService::Diagnose(const QString& Source, bool Rule) const
    {
        QList<Problem> Issues;
        const auto Syntax=script::CheckLuaSyntax(Source.toUtf8().toStdString());
        const auto Text=code(Source);
        if (!Syntax.HasValue()) {
            const auto Raw=QString::fromStdString(Syntax.Failure().code_);
            const auto Where=QRegularExpression(R"(:(\d+):\s*)").match(Raw);
            auto Message=Where.hasMatch() ? Raw.mid(Where.capturedEnd()) : Raw;
            const int Line=Where.captured(1).toInt();
            const auto Opening=QRegularExpression(R"(to close '[^']+' at line (\d+))").match(Message);
            const auto LineStart=[&](int Number) {
                int Offset=0;
                for (int I=1;I<Number;++I) {
                    const auto End=Source.indexOf('\n',Offset);
                    if (End<0) break;
                    Offset=int(End+1);
                }
                return Offset;
            };
            int Offset=LineStart(Opening.hasMatch() ? Opening.captured(1).toInt() : Line);
            const bool Unexpected=Message.contains("unexpected symbol near");
            if (Message.contains("')' expected") || Unexpected) {
                int Depth=0;
                QString Function;
                const int Limit=Unexpected ? LineStart(Line) : int(Text.size());
                for (int I=Limit-1;I>=0;--I) {
                    if (Text[I]==')') ++Depth;
                    if (Text[I]!='(') continue;
                    if (Depth) { --Depth; continue; }
                    const auto Name=QRegularExpression(R"(([\w.:]+)\s*$)").match(Text.left(I));
                    if (Name.hasMatch() && (!Unexpected || Text.left(Limit).trimmed().endsWith(','))) {
                        Function=Name.captured(1);
                        Offset=int(Name.capturedStart(1));
                    }
                    break;
                }
                if (!Function.isEmpty()) Message=QCoreApplication::translate("LuaLanguageService","%1 호출이 닫히지 않았습니다. ')'가 필요합니다.").arg(Function);
                else if (Unexpected) Message=QCoreApplication::translate("LuaLanguageService","%1 근처에 예상하지 못한 기호가 있습니다.").arg(Message.section("near ",1));
                else Message=QCoreApplication::translate("LuaLanguageService","닫는 괄호 ')'가 필요합니다.");
            } else if (Message.contains("'end' expected")) Message=QCoreApplication::translate("LuaLanguageService","블록을 닫는 'end'가 필요합니다.");
            else if (Message.contains("unfinished string")) Message=QCoreApplication::translate("LuaLanguageService","문자열의 따옴표가 닫히지 않았습니다.");
            else if (Message.contains("'=' expected")) Message=QCoreApplication::translate("LuaLanguageService","대입 기호 '='가 필요합니다.");
            else if (Message.contains("syntax error near")) Message=QCoreApplication::translate("LuaLanguageService","%1 근처의 문법을 확인하세요.").arg(Message.section("near ",1));
            else if (Message.contains("<name> expected")) Message=QCoreApplication::translate("LuaLanguageService","변수 또는 필드 이름이 필요합니다.");
            const int End=int(Source.indexOf('\n',Offset));
            Issues.append({Offset,qMax(1,(End<0 ? int(Source.size()) : End)-Offset),Message,{},false,Raw});
        }
        static const QRegularExpression Names(R"(\b(?:hc(?:\.[a-zA-Z_]\w*)+|plan:\w+)\b)");
        for (const auto& M : Names.globalMatch(Text)) {
            const auto Name=M.captured();
            if (Name=="hc.args" || Name=="hc.args.source" || (!Rule && (Name=="hc.apiVersion" || Name=="hc.null" || Name=="hc.jobs"))) continue;
            const auto* Entry=Find(Name);
            QString Message, Fix;
            if (!Entry) {
                bool Space=false;
                for (const auto& Api : entries_) {
                    const auto Other=q(Api.name_);
                    if (Other.startsWith(Name+".")) { Space=true; break; }
                    if (Other.section('.',0,-2)==Name.section('.',0,-2) && Api.Allowed(Rule) &&
                        Other.left(Name.size()-1)==Name.chopped(1)) Fix=Other;
                }
                if (Space) continue;
                Message=QCoreApplication::translate("LuaLanguageService","알 수 없는 API 이름입니다.");
            } else if (!Entry->Allowed(Rule)) {
                Message=Rule ? QCoreApplication::translate("LuaLanguageService","규칙 모드에서는 이 수동 API를 쓸 수 없습니다.") : QCoreApplication::translate("LuaLanguageService","규칙 실행 프로필에서만 사용할 수 있습니다.");
                const auto Alternate="plan:"+Name.section('.',-1);
                if (Rule && Name.startsWith("hc.fs.") && Find(Alternate)) Fix=Alternate;
            }
            if (!Message.isEmpty()) {
                Issues.append({int(M.capturedStart()),int(M.capturedLength()),Name+" · "+Message,Fix});
                if (Issues.size()>=100) break;
            }
        }
        return Issues;
    }

    QString LuaLanguageService::FieldType(const QString& Key)
    {
        const auto* Field=tag::Definition(Key);
        if (!Field) return {};
        QString Type;
        switch (Field->type_) {
        case meta::Type::Integer: Type=QCoreApplication::translate("LuaLanguageService","정수"); break;
        case meta::Type::Real: Type=QCoreApplication::translate("LuaLanguageService","실수"); break;
        case meta::Type::DateTime: Type=QCoreApplication::translate("LuaLanguageService","날짜와 시간"); break;
        case meta::Type::Binary: Type=QCoreApplication::translate("LuaLanguageService","바이너리"); break;
        default: Type=QCoreApplication::translate("LuaLanguageService","텍스트"); break;
        }
        if (Field->multiple_) Type+=QCoreApplication::translate("LuaLanguageService"," · 다중값");
        return Type;
    }

    QString LuaLanguageService::Provider(const QString& Key)
    {
        QStringList Providers;
        using K=tag::Kind;
        static const auto Audio=tag::EditableFields(K::Audio,true);
        static const auto Photo=tag::EditableFields(K::Photo,true);
        static const auto Video=tag::EditableFields(K::Video,true);
        if (Audio.contains(Key) || Key=="tag.duration" || Key=="tag.bitrate") Providers.append(QCoreApplication::translate("LuaLanguageService","오디오"));
        if (Photo.contains(Key) || Key.startsWith("tag.photo.")) Providers.append(QCoreApplication::translate("LuaLanguageService","사진"));
        if (Video.contains(Key) || Key.startsWith("tag.video.")) Providers.append(QCoreApplication::translate("LuaLanguageService","동영상"));
        return QCoreApplication::translate("LuaLanguageService","%1 공급자").arg(Providers.join("/"));
    }

    Suggestion LuaLanguageService::Complete(const QString& Before, const QStringList& RawFields) const
    {
        Suggestion Out;
        QSet<QString> Seen;
        const auto Add=[&](const QString& Name,const QString& Detail,const QString& Description=QString{}) {
            if (Name.isEmpty() || Seen.contains(Name)) return;
            Seen.insert(Name);
            document::CompletionDisplayItem Item;
            Item.label=Item.insertText=Name;
            Item.detail=Detail;
            Item.description=Description;
            Item.kind=Out.owner_.endsWith(':') ? 2 : Detail.startsWith('(') || Detail=="Lua 5.4" ? 3 : 5;
            Out.items_.append(Item);
        };
        int At=int(Before.size());
        while (At>0 && word(Before[At-1])) --At;
        const auto Word=Before.mid(At);
        const auto Clean=code(Before);
        if (At>0 && (Before[At-1]=='\'' || Before[At-1]=='"') && Word.startsWith("tag")) {
            Out.prefix_=Word;
            for (const auto& Key : RawFields) Add(Key,QCoreApplication::translate("LuaLanguageService","원본 키"));
            for (const auto& Field : tag::Schema) Add(q(Field.id_),QCoreApplication::translate("LuaLanguageService","태그 필드"));
            return Out;
        }
        if (!Word.isEmpty() && !Clean.endsWith(Word)) return Out;
        const auto Cut=qMax(Word.lastIndexOf('.'),Word.lastIndexOf(':'))+1;
        Out.owner_=Word.left(Cut);
        Out.prefix_=Word.mid(Cut);
        const auto FieldRoot=fieldOwner(Out.owner_,Clean);
        if (!FieldRoot.isEmpty()) {
            for (const auto& Field : tag::Schema) {
                const auto Key=q(Field.id_);
                if (Key.startsWith(FieldRoot) && !Key.mid(FieldRoot.size()).contains('.'))
                {
                    Add(Key.mid(FieldRoot.size()),FieldType(Key),QCoreApplication::translate("LuaLanguageService","tag 스키마 · %1 · Tab 넣기").arg(Provider(Key)));
                }
            }
            std::ranges::sort(Out.items_,{},&document::CompletionDisplayItem::label);
        } else if (Out.owner_.startsWith("hc.") || Out.owner_=="plan:" || Out.owner_=="wdx:") {
            for (const auto& Api : entries_) {
                const auto Full=q(Api.name_);
                if (!Full.startsWith(Out.owner_)) continue;
                const auto Tail=Full.mid(Out.owner_.size());
                if (Tail.contains('.')) Add(Tail.section('.',0,0),QCoreApplication::translate("LuaLanguageService","이름 공간"));
                else Add(Tail,"("+q(Api.params_)+")",q(Api.description_));
            }
            if (Out.owner_=="hc.") Add("args",QCoreApplication::translate("LuaLanguageService","실행 인수"));
            if (Out.owner_=="hc.args.") Add("source",QCoreApplication::translate("LuaLanguageService","승인한 폴더"));
        } else {
            static const QMap<QString,QString> Libraries{
                {"","hc assert error ipairs next pairs rawequal rawget rawlen rawset select setmetatable getmetatable tonumber tostring type table string math utf8"},
                {"table.","concat insert move pack remove sort unpack"},
                {"string.","byte char dump find format gmatch gsub len lower match pack packsize rep reverse sub unpack upper"},
                {"math.","abs acos asin atan ceil cos deg exp floor fmod huge log max maxinteger min mininteger modf pi rad random randomseed sin sqrt tan tointeger type ult"},
                {"utf8.","char charpattern codepoint codes len offset"}};
            for (const auto& S : Libraries.value(Out.owner_).split(' ',Qt::SkipEmptyParts)) Add(S,"Lua 5.4");
            if (Out.owner_.isEmpty()) {
                static const QRegularExpression Local(R"(\b(?:local(?:\s+function)?|for)\s+([\w_, ]+?)(?=\s*(?:=|\bin\b|\(|\n|$)))");
                for (const auto& M : Local.globalMatch(Clean))
                    for (const auto& S : M.captured(1).split(',')) Add(S.trimmed(),QCoreApplication::translate("LuaLanguageService","지역 변수"));
            } else if (Out.owner_=="m.") {
                for (const auto& S : {"kind","tag","photo","video","file"}) Add(S,"hc.meta.read");
            }
        }
        return Out;
    }

    Call LuaLanguageService::Tip(const QString& Before) const
    {
        const auto Text=code(Before);
        int Depth=0, Number=0;
        for (int I=int(Text.size())-1; I>=0; --I) {
            const auto C=Text[I];
            if (QString(")]}").contains(C)) ++Depth;
            else if (QString("([{").contains(C)) {
                if (Depth) { --Depth; continue; }
                if (C!='(') continue;
                const auto Name=QRegularExpression("([\\w.:]+)\\s*$").match(Text.left(I)).captured(1);
                return {Find(Name),Number,int(Text.lastIndexOf(Name,I))};
            } else if (C==',' && !Depth) ++Number;
        }
        return {};
    }

    QString LuaLanguageService::Symbol(const QString& Source, int Cursor) const
    {
        int Start=Cursor,End=Cursor;
        while (Start>0 && word(Source[Start-1])) --Start;
        while (End<Source.size() && word(Source[End])) ++End;
        return Source.mid(Start,End-Start);
    }
}
