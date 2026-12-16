#include "stdafx.h"
#include "ruleDocument.hpp"

/// 모듈
#include "ruleScope.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTime>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcruleDocument,"hc.rule")

namespace hc::rules
{
    namespace {
        QString normalized(QString S)
        {
            S.replace("\r\n","\n");
            while (S.endsWith('\n')) S.chop(1);
            return S;
        }
        // Literal strings only. Rule data must never be interpreted as Lua code.
        QString literal(const QString& Value)
        {
            QString Out="\"";
            for (const auto C : Value) {
                if (C.unicode()<32) Out+="\\"+QString::number(C.unicode()).rightJustified(3,'0');
                else {
                    if (C=='"' || C=='\\') Out+='\\';
                    Out+=C;
                }
            }
            return Out+'"';
        }
    }

    Document Document::Example()
    {
        Document D;
        auto Add=[&](QString Name,QString Kind,QString Fields,QString Pattern) {
            D.rows_.append(QJsonObject{{"title",Name},{"kind",Kind},{"fields",Fields},{"pattern",Pattern},
                {"enabled",!Kind.isEmpty()},{"action",Kind.isEmpty() ? "skip" : "move"}});
        };
        Add(QObject::tr("사진 — 촬영 연·월 폴더로"),"image","photo.taken","{yyyy}/{yyyy}-{MM}/{name}");
        Add(QObject::tr("음악 — 아티스트/앨범으로"),"audio","album,albumArtist|artist","{albumArtist|artist}/{year} - {album}/{track:00} {title}.{ext}");
        Add(QObject::tr("TV — 시리즈/시즌으로"),"video","video.episode","{video.show}/{video.season}/{name}");
        Add(QObject::tr("나머지 — 보고만"),"","","{name}");
        D.scope_={{"conflict","number"},{"actions",QJsonArray{"move"}},{"companions",true}};
        D.lua_=D.Generate();
        return D;
    }

    QJsonObject Document::Json() const
    {
        return {{"version",1},{"rules",rows_},{"scope",scope_},{"schedule",schedule_},{"lua",lua_}};
    }

    std::optional<Document> Document::Read(const QByteArray& Bytes)
    {
        if (Bytes.size()>1024*1024) return {};
        const auto J=QJsonDocument::fromJson(Bytes).object();
        if (J["version"]!=1 || !J["rules"].isArray() || !J["scope"].isObject() ||
            !J["schedule"].isObject() || !J["lua"].isString()) return {};
        Document D{J["rules"].toArray(),J["scope"].toObject(),J["schedule"].toObject(),J["lua"].toString()};
        if (D.rows_.size()>64 || D.lua_.contains(QChar::Null) || D.lua_.toUtf8().size()>65536) return {};
        for (const auto V : D.rows_) {
            const auto R=V.toObject();
            if (!R["title"].isString() || !R["enabled"].isBool() || !R["pattern"].isString() ||
                !R["kind"].isString() || !R["fields"].isString() ||
                !QStringList{"move","copy","rename","skip","setTags"}.contains(R["action"].toString())) return {};
        }
        return D;
    }

    QString Document::Generate() const
    {
        if (rows_.isEmpty()) return {};
        QString Body=QStringLiteral(R"lua(local plan = hc.plan.new()
local function first(m, f, keys)
  for key in keys:gmatch("[^|]+") do
    local v = m.tag[key] or f[key]
    local group, field = key:match("^(%w+)%.(.+)$")
    if group and type(m[group]) == "table" then v = m[group][field] end
    if key == "yyyy" then v = tostring(m.photo.taken or ""):sub(1,4) end
    if key == "MM" then v = tostring(m.photo.taken or ""):sub(6,7) end
    if type(v) == "table" then v = v[1] end
    if v and v ~= "" then return v end
  end
end
local function matches(m, f, kind, fields)
  if kind ~= "" and kind ~= m.kind then return false end
  for keys in fields:gmatch("[^,]+") do
    if not first(m, f, keys) then return false end
  end
  return true
end
local function expand(m, f, pattern, fallback)
  local missing = false
  local path = pattern:gsub("{([^{}:]+):?(0*)}", function(keys, zeros)
    local v = first(m, f, keys)
    if not v then missing = true return "_" end
    if #zeros > 0 and #zeros <= 16 and math.tointeger(v) then
      v = string.format("%0"..#zeros.."d", v)
    end
    return hc.path.sanitize(v)
  end)
  if missing and not fallback then return nil end
  return path
end
for f in hc.fs.walk(hc.args.source, {recurse=true}) do
  local m = hc.meta.read(f)
)lua");
        int N=0;
        bool First=true;
        for (const auto V : rows_) {
            ++N;
            const auto R=V.toObject();
            if (!R["enabled"].toBool()) continue;
            const auto Action=R["action"].toString();
            QString Condition="matches(m, f, "+literal(R["kind"].toString())+", "+literal(R["fields"].toString())+")";
            if (R.contains("conditions")) {
                Condition.clear();
                for (const auto V : R["conditions"].toArray()) {
                    auto C=V.toObject();
                    const auto Field=C["field"].toString(),Op=C["op"].toString();
                    const auto Value=literal(C["value"].toString());
                    const auto Key=Field=="kind" ? QString("m.kind") : "first(m, f, "+literal(Field)+")";
                    QString Expr;
                    if (Op=="eq") Expr="tostring("+Key+" or '') == "+Value;
                    else if (Op=="contains") Expr="string.find(tostring("+Key+" or ''), "+Value+", 1, true)";
                    else if (Op=="empty") Expr="not "+Key;
                    else Expr=Key;
                    if (!Condition.isEmpty()) Condition=C["or"].toBool() ? "("+Condition+") or " : "("+Condition+") and ";
                    Condition+=Expr;
                }
                if (Condition.isEmpty()) Condition="true";
            }
            Body+=(First ? "  if " : "  elseif ")+Condition+" then\n    plan.rule = "+QString::number(N)+"\n";
            First=false;
            if (Action=="skip") Body+="    plan:skip(f, 'skip')\n";
            else if (Action=="setTags") Body+="    plan:setTags(f, {["+literal(R["tag"].toString())+"]="+literal(R["value"].toString())+"})\n";
            else if (Action=="move" || Action=="copy" || Action=="rename") {
                Body+="    local dest = expand(m, f, "+literal(QString(R["pattern"].toString()).replace(QChar(92),QChar(47)).replace('[','{').replace(']','}'))+", "+(R["fallback"].toBool()?"true":"false")+")\n";
                Body+="    if dest then plan:"+Action+"(f, dest) else plan:skip(f, 'missing') end\n";
            } else return {};
        }
        if (!First) Body+="  else\n";
        Body+="    plan:skip(f, 'unchanged')\n";
        if (!First) Body+="  end\n";
        Body+="end\nreturn plan:commit()\n";
        return "-- hc-generated sha256="+QString::fromLatin1(QCryptographicHash::hash(Body.toUtf8(),QCryptographicHash::Sha256).toHex())+"\n"+Body;
    }

    bool Document::Generated() const
    {
        const auto Expected=Generate();
        return !Expected.isEmpty() && normalized(lua_)==normalized(Expected);
    }

    Rule Document::Spec() const
    {
        Rule S;
        S.source_=QDir::fromNativeSeparators(scope_["source"].toString());
        S.destination_=QDir::fromNativeSeparators(scope_["destination"].toString());
        S.script_=lua_.toUtf8();
        S.conflict_=scope_["conflict"].toString("skip");
        for (const auto A : scope_["actions"].toArray()) S.actions_.append(A.toString());
        if (scope_["companions"].toBool()) S.companions_={{"copy",true},{"move",true},{"rename",true}};
        if (scope_["companions"].isObject()) S.companions_=scope_["companions"].toObject();
        S.roots_=S.source_.split(';',Qt::SkipEmptyParts);
        for (auto& Root : S.roots_) Root=QDir::cleanPath(Root.trimmed());
        S.source_=S.roots_.value(0);
        S.reportScope_=true;
        if (!rows_.isEmpty()) {
            S.actions_.clear();
            S.destination_.clear();
            for (const auto V : rows_) {
                const auto R=V.toObject();
                const auto Action=R["action"].toString();
                const auto Root=QDir::fromNativeSeparators(R["destination"].toString(scope_["destination"].toString()));
                const auto Policy=R["conflict"].toString(S.conflict_);
                const bool Enabled=R["enabled"].toBool() && Action!="skip";
                const auto Dest=Action=="setTags" ? S.source_ : Root;
                S.routes_.append(QJsonObject{{"enabled",Enabled},{"title",R["title"]},{"kind",R["kind"]},{"destination",Dest},{"action",Action},{"conflict",Policy}});
                if (!Enabled) continue;
                if (S.destination_.isEmpty()) S.destination_=Dest;
                if (!S.actions_.contains(Action)) S.actions_.append(Action);
            }
            if (S.actions_.isEmpty()) S.destination_=S.source_;
        }
        else if (!scope_["conflict"].isString()) S.actions_.clear();
        S.definition_=fingerprint(Json());
        return S;
    }

    QString Document::Subtitle() const
    {
        QStringList Info;
        int N=0;
        for (const auto V : rows_) N+=V.toObject()["enabled"].toBool();
        if (Generated()) Info<<QObject::tr("규칙 %1").arg(N);
        const auto Mode=schedule_["mode"].toString(), Time=schedule_["time"].toString();
        if (Mode=="daily") Info<<QObject::tr("매일 %1").arg(Time);
        if (Mode=="weekly") Info<<QObject::tr("매주 %1 %2").arg(QObject::tr("월화수목금토일").mid(schedule_["day"].toInt(1)-1,1),Time);
        if (Mode=="interval") Info<<QObject::tr("%1분마다").arg(schedule_["minutes"].toInt());
        if (schedule_["watch"].toBool()) Info<<QObject::tr("폴더 변경 시");
        if (schedule_["jobs"].toBool()) Info<<QObject::tr("파일 작업 완료 시");
        return Info.join(" · ");
    }
}
