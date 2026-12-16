#include "qtAutomation.hpp"
#include "automation/ruleDocument.hpp"
#include <QJsonArray>
#include "commonLibs/scripting/luaRuntime.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include "settings/appSettings.hpp"
#include <QSet>

namespace hc::automation {
namespace {
Error LibraryError(const char* Code) { return {ErrorCategory::InvalidRequest, Code}; }
bool ValidText(const QJsonValue& Value, int Limit) { return Value.isString() && Value.toString().size() <= Limit && !Value.toString().contains(QChar::Null); }
}
Result<QList<SavedScript>> DecodeLibrary(const QByteArray& Bytes)
{
    if (Bytes.size() > 8 * 1024 * 1024) return LibraryError("automation-library-size");
    QJsonParseError Error; const auto Doc = QJsonDocument::fromJson(Bytes, &Error);
    if (Error.error != QJsonParseError::NoError || !Doc.isObject()) return LibraryError("automation-library-json");
    const auto Object = Doc.object(); const auto Version = Object.value("version").toInt(-1);
    if (!Object.value("version").isDouble() || Object.value("version").toDouble() != Version || Version < 0 || Version > 2) return LibraryError("automation-library-version");
    if (!Object.value("scripts").isArray() || Object.value("scripts").toArray().size() > 64) return LibraryError("automation-library-count");
    QList<SavedScript> Scripts; QSet<QString> Ids, Shortcuts;
    for (const auto& Value : Object.value("scripts").toArray()) {
        if (!Value.isObject()) return LibraryError("automation-library-record"); const auto Record = Value.toObject();
        if (!ValidText(Record["id"],64) || Record["id"].toString().isEmpty() || !ValidText(Record["title"],80) || Record["title"].toString().trimmed().isEmpty()
            || !ValidText(Record["source"],65536)) return LibraryError("automation-library-record");
        if (Version >= 1 && (!ValidText(Record["shortcut"],128) || !Record["toolbar"].isBool())) return LibraryError("automation-library-record");
        SavedScript Script{Record["id"].toString(),Record["title"].toString(),Record["source"].toString(),Record["shortcut"].toString(),Record["toolbar"].toBool()};
        if (Version >= 2) Script.language_ = Record["language"].toString();
        if (Script.language_ != "dsl" && Script.language_ != "lua" && Script.language_ != "rule") return LibraryError("automation-library-language");
        if (Record.contains("document")) {
            Script.document_=Record["document"].toObject();
            const auto D=rules::Document::Read(QJsonDocument(Script.document_).toJson(QJsonDocument::Compact));
            if (!D || Script.language_!="rule" || D->lua_!=Script.source_) return LibraryError("automation-library-record");
            Script.approval_=QByteArray::fromBase64(Record["approval"].toString().toLatin1());
        }
        const bool Valid = Script.language_ != "dsl" ? script::CheckLuaSyntax(Script.source_.toUtf8().toStdString()).HasValue() : Compile(Script.source_).HasValue();
        if (Ids.contains(Script.id_) || !Valid) return LibraryError("automation-library-id-or-source");
        Ids.insert(Script.id_);
        if (!Script.shortcut_.isEmpty()) {
            const QKeySequence Sequence(Script.shortcut_, QKeySequence::PortableText);
            const auto Required = Qt::ControlModifier | Qt::AltModifier;
            if (Sequence.count() != 1 || Sequence[0].key() == Qt::Key_unknown || (Sequence[0].keyboardModifiers() & Required) != Required)
                return LibraryError("automation-shortcut-requires-ctrl-alt");
            Script.shortcut_ = Sequence.toString(QKeySequence::PortableText);
            if (Shortcuts.contains(Script.shortcut_)) return LibraryError("automation-shortcut-duplicate");
            Shortcuts.insert(Script.shortcut_);
        }
        Scripts.append(std::move(Script));
    }
    return Scripts;
}
Result<QByteArray> EncodeLibrary(const QList<SavedScript>& Scripts)
{
    QJsonArray Records;
    for (const auto& Script : Scripts) {
        QJsonObject Record{{"id",Script.id_},{"title",Script.title_},{"source",Script.source_},{"shortcut",Script.shortcut_},{"toolbar",Script.toolbar_},{"language",Script.language_}};
        if (!Script.document_.isEmpty()) {
            Record["document"]=Script.document_;
            Record["approval"]=QString::fromLatin1(Script.approval_.toBase64());
        }
        Records.append(Record);
    }
    auto Bytes = QJsonDocument(QJsonObject{{"version",2},{"scripts",Records}}).toJson(QJsonDocument::Compact);
    auto Valid = DecodeLibrary(Bytes); if (!Valid.HasValue()) return Valid.Failure(); return Bytes;
}
Result<QList<SavedScript>> LibraryStore::Load()
{
    loaded_ = false; pending_.clear();
    if (!settings_.Writable()) return LibraryError("automation-library-read");
    original_ = hc::settings::JsonBytes(settings_.Read(hc::settings::Section::Automation));
    auto Result = DecodeLibrary(original_); loaded_ = Result.HasValue(); return Result;
}
Result<Unit> LibraryStore::Save(const QList<SavedScript>& Scripts)
{
    if (!loaded_) return LibraryError("automation-library-not-loaded");
    auto Encoded = EncodeLibrary(Scripts); if (!Encoded.HasValue()) return Encoded.Failure();
    const auto Current = hc::settings::JsonBytes(settings_.Read(hc::settings::Section::Automation));
    if (Current != original_ && (pending_.isEmpty() || Current != pending_)) return LibraryError("automation-library-changed");
    if (!settings_.Put(hc::settings::Section::Automation, hc::settings::JsonObject(Encoded.Value()))) {
        pending_ = Encoded.Value(); return LibraryError("automation-library-write");
    }
    original_ = Encoded.Value(); pending_.clear(); return Unit{};
}
}
