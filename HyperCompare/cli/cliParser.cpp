#include "stdafx.h"
#include "runtime/session.hpp"
#include "runtime/compareStorage.hpp"
#include "runtime/requestFile.hpp"
#include "runtime/compareLanguage.hpp"
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>

namespace hc::compare
{
    Parsed Parse(const QStringList& Arguments, bool Console)
    {
        Parsed result; auto& request = result.request_;
        // Preserve headless intent even when option validation fails before role mapping.
        request.headless_ = Console || Arguments.contains("-headless") || Arguments.contains("--headless");
        QCommandLineParser parser;
        parser.setApplicationDescription("HyperCompare: independent file and directory comparison\n"
            "HyperCompare.exe -file1 \"D:\\left.cpp\" -file2 \"C:\\right.cpp\"\n"
            "Three independent files: -file1 LEFT -file2 CENTER -file3 RIGHT\n"
            "Three-way merge: -mode merge -base BASE -file1 LEFT -file2 RIGHT -output RESULT\n"
            "Paths accept existing mapped drives and UNC shares using the current Windows session.\n"
            "Example: -file1 \\\\server\\share\\left.txt -file2 Z:\\right.txt");
        parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
        const auto flag = [&](const QString& Name, const QString& Description) { parser.addOption({Name, Description}); };
        const auto value = [&](const QString& Name, const QString& Description) { parser.addOption({Name, Description, "value"}); };
        flag("help", "Show supported options."); flag("version", "Show product and CLI schema versions.");
        value("request", "Schema 1 request JSON; relative paths resolve from its directory (maximum 1 MiB).");
        for (const auto& name : {"file1", "file2", "file3", "base", "output"}) value(name, "Path for this input/output role.");
        value("mode", "auto, compare, merge, directory, directory-merge, apply, recover, batch, capabilities, probe.");
        value("manifest", "Batch schema 1 JSON manifest; maximum 4 MiB and 1000 jobs.");
        value("jobs", "Batch concurrent jobs: 1 (default) or 2."); flag("failfast", "Stop starting batch jobs after exit code 2; differences do not stop the batch.");
        value("format", "text or json. stdout contains only this report."); value("report", "Report file; '-' means stdout.");
        flag("include-content", "Include bounded DOCX paragraph text in JSON reports; default reports contain locations only.");
        value("encoding", "Explicit UTF-8, UTF-16LE, UTF-16BE or CP949 for all inputs.");
        for (const auto& name : {"encoding1", "encoding2", "encoding3"}) value(name, "Per-input auto, UTF-8, UTF-16LE, UTF-16BE or CP949; encoding3 also applies to BASE.");
        value("text-equality", "Text identity: content (default; encoding/BOM differences are informational) or bytes. Line endings remain significant.");
        value("takeall", "Explicit whole-side selection for two-way merge: left or right.");
        value("planout", "Export a text merge decision template or directory merge plan to a new JSON file (headless only).");
        value("decisions", "Apply a JSON decision plan bound to the current inputs (headless only).");
        value("memory-mib", "Controller analysis admission budget (256..2048 MiB, default 2048); cooperative parent checks plus shared worker reservations, not an OS-wide hard cap.");
        value("timeout-ms", "Cooperative request deadline in milliseconds (100..3600000); pending native/network I/O may exceed it.");
        value("include", "Directory include globs separated by ';'; filename or root-relative path with '/'.");
        value("exclude", "Directory exclusion globs separated by ';'; matching directories are pruned.");
        value("directory-level", "bytes (default), text (encoding/BOM-independent, up to 16 MiB per file; binary/oversized uses bytes), or metadata.");
        value("directory-pair", "Independent three-folder operation pair: 1:2 (default), 1:3 or 2:3. Links are compared as objects without traversal; exclude links before merge.");
        flag("copy-metadata", "Directory-merge: preserve copied file modification time and basic attributes.");
        flag("copy-acl", "Directory-merge: copy file DACL using destination inheritance rules; interrupted unrecorded ACL commits require recovery review.");
        flag("copy-streams", "Directory-merge: preserve and verify named file data streams (ADS).");
        value("theme", "GUI theme: light or dark.");
        value("semantic", "auto (default C/C++ function relations) or off. Syntactic annotations never resolve merge conflicts.");
        value("syntax", "Language for highlighting and function relations: auto (default; file suffix or first line), c, cpp, python, json, xml or none.");
        value("archive-password1-file", "UTF-8 password file for LEFT; a JSON string array supplies separate nested passwords. Passwords are never command-line values.");
        value("archive-engine", "native (default, ZIP/7z/RAR and rewrite), or zip (legacy strict read-only ZIP decoder).");
        value("archive-password2-file", "UTF-8 password file for RIGHT.");
        value("archive-members1", "Nested LEFT archive ordinal chain as a JSON array, maximum depth 4.");
        value("archive-members2", "Nested RIGHT archive ordinal chain as a JSON array, maximum depth 4.");
        flag("hex", "Compare raw bytes regardless of detected file format.");
        value("hex-alignment", "Hex alignment: none, fast, complete.");
        flag("headless", "Run without a GUI."); flag("gui", "Open the GUI (console launcher waits).");
        flag("reuse", "Send this GUI request to the current session's HyperCompare host.");
        value("wait-timeout-ms", "GUI request wait deadline (100..3600000); default unlimited. Timeout keeps the window and unsaved edits.");
        flag("wait", "Return the completed request status."); flag("exitcode", "Return comparison/merge status; GUI requires -wait.");
        flag("overwrite", "Allow replacing an existing output, subject to revision validation.");
        value("plan", "Reviewed directory plan to apply with -mode apply.");
        value("journal", "Directory apply journal, or .hcsave for -mode recover (omit to list local recovery records).");
        flag("resume", "Verify and resume an interrupted directory plan.");
        flag("allowdelete", "Authorize the reviewed plan removals; no implicit recursive deletion.");
        flag("mirror", "Directory plan: include removals for output-only paths; apply requires explicit deletion authorization.");
        flag("dryrun", "Compute without writing the merge output.");
        result.help_ = parser.helpText();
        const auto fail = [&](QString Text) { result.error_ = std::move(Text); return result; };
        if (!parser.parse(Arguments)) return fail(parser.errorText());
        if (!parser.positionalArguments().isEmpty()) return fail("Use -file1/-file2; positional arguments are not accepted.");
        QSet<QString> seen;
        for (const auto& name : parser.optionNames())
        { if (seen.contains(name)) return fail("Duplicate option: " + name); seen.insert(name); }
        request.help_ = parser.isSet("help"); request.version_ = parser.isSet("version");
        if (request.help_ || request.version_) return result;
        if (parser.isSet("archive-engine")) { request.archiveEngine_ = parser.value("archive-engine"); if (!QStringList{"native", "zip"}.contains(request.archiveEngine_)) return fail("Unsupported archive engine."); }
        for (int side = 0; side < 2; ++side) {
            request.archivePasswordFiles_[side] = parser.value(side ? "archive-password2-file" : "archive-password1-file");
            if (!request.archivePasswordFiles_[side].isEmpty()) request.protectedInputs_.append(request.archivePasswordFiles_[side]);
            const auto name = side ? "archive-members2" : "archive-members1";
            if (parser.isSet(name)) { const auto document = QJsonDocument::fromJson(parser.value(name).toUtf8()); if (!document.isArray() || document.array().size() > 4) return fail("Invalid archive ordinal chain."); request.archiveMembers_[side] = document.array(); for (const auto& value : request.archiveMembers_[side]) if (!value.isDouble() || value.toInt(-1) < 0 || value.toDouble() != value.toInt()) return fail("Invalid archive ordinal."); }
        }
        if (parser.isSet("request"))
        {
            if (parser.value("request").isEmpty()) return fail("Empty request path.");
            QStringList overrides;
            for (const auto& name : parser.optionNames())
            {
                if (name == "request") continue;
                if (!QStringList{"headless", "gui", "wait", "exitcode", "format", "report", "timeout-ms", "memory-mib", "include-content", "reuse", "wait-timeout-ms"}.contains(name)) return fail("Option cannot be combined with -request: " + name);
                overrides << '-' + name; if (QStringList{"format", "report", "timeout-ms", "memory-mib", "wait-timeout-ms"}.contains(name)) overrides << parser.value(name);
            }
            return ParseRequestFile(parser.value("request"), overrides, Console);
        }
        request.hex_ = parser.isSet("hex");
        if (parser.isSet("hex-alignment")) { request.hexAlignment_ = parser.value("hex-alignment"); request.hex_ = true; if (!QStringList{"none", "fast", "complete"}.contains(request.hexAlignment_)) return fail("Invalid Hex alignment."); }
        request.file1_ = parser.value("file1"); request.file2_ = parser.value("file2");
        request.file3_ = parser.value("file3"); request.base_ = parser.value("base"); request.output_ = parser.value("output");
        if (parser.isSet("directory-pair")) {
            const auto pair = parser.value("directory-pair"); if (pair == "1:2") request.directoryPair_ = {0, 1}; else if (pair == "1:3") request.directoryPair_ = {0, 2}; else if (pair == "2:3") request.directoryPair_ = {1, 2}; else return fail("Invalid directory pair.");
        }
        request.encoding_ = parser.value("encoding"); request.report_ = parser.value("report");
        if (parser.isSet("text-equality")) request.textEquality_ = parser.value("text-equality");
        if (request.textEquality_ != "content" && request.textEquality_ != "bytes") return fail("Invalid text-equality.");
        for (int i = 0; i < 3; ++i)
        {
            const auto name = "encoding" + QString::number(i + 1);
            if (parser.isSet(name))
            {
                const auto codec = parser.value(name);
                if (!QStringList{"auto", "UTF-8", "UTF-16LE", "UTF-16BE", "CP949"}.contains(codec)) return fail("Invalid role encoding.");
                request.inputEncodings_[i] = codec;
            }
        }
        request.takeAll_ = parser.value("takeall"); request.theme_ = parser.value("theme");
        if (parser.isSet("semantic")) request.semantic_ = parser.value("semantic");
        if (request.semantic_ != "auto" && request.semantic_ != "off") return fail("Invalid semantic mode.");
        if (parser.isSet("syntax")) request.syntax_ = parser.value("syntax");
        if (request.syntax_ != "auto" && !CompareSyntaxChoices().contains(request.syntax_)) return fail("Invalid syntax language.");
        for (const auto& name : {"include", "exclude"})
        {
            if (!parser.isSet(name)) continue;
            const auto patterns = parser.value(name).split(';');
            if (patterns.size() > 32) return fail("Too many directory filters.");
            for (const auto& pattern : patterns)
                if (pattern.isEmpty() || pattern.size() > 256 || pattern.contains('\\')) return fail("Invalid directory filter.");
            (QString(name) == "include" ? request.directory_.include_ : request.directory_.exclude_) = patterns;
        }
        request.preferDirectorySetting_ = !Console && !parser.isSet("directory-level");
        if (parser.isSet("directory-level")) request.directory_.level_ = parser.value("directory-level");
        if (request.directory_.level_ != "bytes" && request.directory_.level_ != "metadata" && request.directory_.level_ != "text") return fail("Invalid directory-level.");
        if ((parser.isSet("include") || parser.isSet("exclude") || parser.isSet("directory-level")) &&
            !QStringList{"auto", "directory", "directory-merge"}.contains(parser.isSet("mode") ? parser.value("mode") : "auto")) return fail("Directory options require auto or directory mode.");
        request.planOut_ = parser.value("planout"); request.decisions_ = parser.value("decisions");
        for (const auto& name : {"planout", "decisions"})
            if (parser.isSet(name) && parser.value(name).isEmpty()) return fail("Empty path: " + QString(name));
        if (parser.isSet("mode")) request.mode_ = parser.value("mode");
        request.directoryCopy_ = {parser.isSet("copy-metadata"), true, parser.isSet("copy-acl"), parser.isSet("copy-streams")};
        if ((request.directoryCopy_.metadata_ || request.directoryCopy_.acl_ || request.directoryCopy_.streams_) && request.mode_ != "directory-merge") return fail("Copy options require -mode directory-merge; apply uses the saved plan policy.");
        if (parser.isSet("format")) request.format_ = parser.value("format");
        if (parser.isSet("headless") && parser.isSet("gui")) return fail("-gui and -headless are mutually exclusive.");
        request.gui_ = parser.isSet("gui"); request.headless_ = parser.isSet("headless") || (Console && !request.gui_);
        request.wait_ = parser.isSet("wait") || Console;
        request.reuse_ = parser.isSet("reuse");
        if ((request.reuse_ || parser.isSet("wait-timeout-ms")) && request.headless_) return fail("GUI reuse/wait timeout requires GUI mode.");
        if (parser.isSet("wait-timeout-ms"))
        {
            bool valid = false; request.guiWaitMs_ = parser.value("wait-timeout-ms").toInt(&valid);
            if (!request.wait_ || !valid || request.guiWaitMs_ < 100 || request.guiWaitMs_ > 3600000) return fail("Invalid GUI wait-timeout-ms or missing -wait.");
        }
        request.overwrite_ = parser.isSet("overwrite"); request.dryRun_ = parser.isSet("dryrun");
        request.includeContent_ = parser.isSet("include-content");
        if (request.includeContent_ && (!request.headless_ || (request.format_ != "json" && request.mode_ != "batch"))) return fail("-include-content requires headless JSON reporting.");
        request.applyPlan_ = parser.value("plan"); request.journal_ = parser.value("journal");
        request.resume_ = parser.isSet("resume"); request.allowDelete_ = parser.isSet("allowdelete");
        if (request.mode_ != "apply" && (parser.isSet("plan") || (parser.isSet("journal") && request.mode_ != "recover") || request.resume_ || request.allowDelete_)) return fail("Apply options require -mode apply.");
        request.mirror_ = parser.isSet("mirror");
        if (request.mirror_ && request.mode_ != "directory-merge") return fail("-mirror requires directory-merge.");
        const bool decisionOptions = !request.planOut_.isEmpty() || !request.decisions_.isEmpty();
        if (decisionOptions && (!request.headless_ || (request.mode_ != "merge" && request.mode_ != "directory-merge"))) return fail("-planout/-decisions require headless -mode merge.");
        if (decisionOptions && request.mode_ != "directory-merge" && !request.takeAll_.isEmpty()) return fail("-takeall cannot be combined with decision plan options.");
        if (!request.planOut_.isEmpty() && !request.decisions_.isEmpty()) return fail("Use -planout and -decisions in separate requests.");
        if (!request.headless_ && (request.dryRun_ || parser.isSet("report") || parser.isSet("format")))
            return fail("-dryrun/-report/-format require headless mode in this version.");
        if (parser.isSet("exitcode") && !request.wait_ && !request.headless_) return fail("-exitcode requires -wait in GUI mode.");
        if (parser.isSet("memory-mib"))
        {
            bool valid = false; request.memoryMiB_ = parser.value("memory-mib").toInt(&valid);
            if (!valid || request.memoryMiB_ < 256 || request.memoryMiB_ > 2048) return fail("Invalid memory-mib.");
        }
        if (parser.isSet("timeout-ms"))
        {
            request.timeoutExplicit_ = true;
            bool valid = false; request.timeoutMs_ = parser.value("timeout-ms").toInt(&valid);
            if (!valid || request.timeoutMs_ < 100 || request.timeoutMs_ > 3600000) return fail("Invalid timeout-ms.");
        }
        if (!QStringList{"auto", "compare", "merge", "directory", "directory-merge", "apply", "recover", "batch", "capabilities", "probe"}.contains(request.mode_)) return fail("Unsupported mode: " + request.mode_);
        if (request.mode_ == "probe" && !request.headless_) return fail("Probe requires headless mode.");
        if (request.mode_ == "batch")
        {
            for (const auto& name : parser.optionNames())
                if (!QStringList{"mode", "manifest", "jobs", "failfast", "headless", "wait", "exitcode", "format", "report", "timeout-ms", "memory-mib", "include-content"}.contains(name)) return fail("Option not valid for batch: " + name);
            if (!request.headless_ || parser.value("manifest").isEmpty()) return fail("Batch requires headless -manifest.");
            request.format_ = parser.isSet("format") ? parser.value("format") : "ndjson"; if (request.format_ != "ndjson") return fail("Batch requires ndjson format.");
            if (parser.isSet("jobs")) { bool valid = false; request.jobs_ = parser.value("jobs").toInt(&valid); if (!valid || request.jobs_ < 1 || request.jobs_ > 2) return fail("Batch jobs must be 1 or 2."); }
            request.manifest_ = QDir::cleanPath(QFileInfo(parser.value("manifest")).absoluteFilePath()); request.failFast_ = parser.isSet("failfast");
            if (!request.report_.isEmpty() && request.report_ != "-") request.report_ = QDir::cleanPath(QFileInfo(request.report_).absoluteFilePath()); return result;
        }
        if (parser.isSet("manifest") || parser.isSet("jobs") || parser.isSet("failfast")) return fail("Batch options require -mode batch.");
        if (!QStringList{"text", "json"}.contains(request.format_)) return fail("Unsupported report format.");
        if (!request.encoding_.isEmpty() && !QStringList{"UTF-8", "UTF-16LE", "UTF-16BE", "CP949"}.contains(request.encoding_)) return fail("Unsupported encoding.");
        if (!request.theme_.isEmpty() && request.theme_ != "light" && request.theme_ != "dark") return fail("Invalid theme.");
        if (request.mode_ == "recover")
        {
            if (!request.headless_ || request.journal_ == "-" || (parser.isSet("journal") && request.journal_.isEmpty())) return fail("Recover requires headless mode and an optional -journal FILE.hcsave.");
            for (const auto& name : parser.optionNames())
                if (!QStringList{"mode", "journal", "headless", "wait", "exitcode", "dryrun", "format", "report", "timeout-ms", "memory-mib"}.contains(name)) return fail("Option not valid for recover: " + name);
            if (!request.report_.isEmpty() && request.report_ != "-") return fail("Recover reports must use stdout to preserve recovery artifacts.");
            if (!request.journal_.isEmpty()) request.journal_ = QDir::cleanPath(QFileInfo(request.journal_).absoluteFilePath()); return result;
        }
        if (request.mode_ == "apply")
        {
            if (!request.headless_ || request.applyPlan_.isEmpty()) return fail("Apply requires headless -plan.");
            for (const auto& name : parser.optionNames())
                if (!QStringList{"mode", "plan", "journal", "resume", "allowdelete", "headless", "wait", "exitcode", "dryrun", "format", "report", "timeout-ms", "memory-mib"}.contains(name)) return fail("Option not valid for apply: " + name);
            for (auto* path : {&request.applyPlan_, &request.journal_, &request.report_})
                if (!path->isEmpty() && *path != "-") *path = QDir::cleanPath(QFileInfo(*path).absoluteFilePath());
            if (request.applyPlan_ == "-" || (parser.isSet("journal") && request.journal_.isEmpty())) return fail("Apply requires file paths.");
            return result;
        }
        if (request.mode_ == "capabilities") return result;
        if (request.file1_.isEmpty() && request.file2_.isEmpty() && !request.headless_ && Arguments.size() == 1) return result;
        if (request.file1_.isEmpty() || request.file2_.isEmpty()) return fail("Both -file1 and -file2 are required.");
        if (!request.base_.isEmpty() && !request.file3_.isEmpty()) return fail("-base and -file3 are mutually exclusive.");
        if (parser.isSet("directory-pair") && (request.file3_.isEmpty() || !QStringList{"auto", "directory", "directory-merge"}.contains(request.mode_))) return fail("directory-pair requires three independent folders.");
        if (parser.isSet("encoding3") && request.base_.isEmpty() && request.file3_.isEmpty()) return fail("encoding3 requires -base or -file3.");
        if (request.mode_ == "directory-merge")
        {
            const auto codec = InputEncoding(request, 0);
            if (InputEncoding(request, 1) != codec || (!request.base_.isEmpty() && InputEncoding(request, 2) != codec)) return fail("DirectoryRoleEncodingUnsupported");
            request.encoding_ = codec;
        }
        if (request.mode_ == "directory-merge")
        {
            if ((request.headless_ && request.planOut_.isEmpty()) || request.output_.isEmpty() || !request.decisions_.isEmpty() || request.dryRun_)
                return fail("directory-merge requires -output and headless requests also require -planout; use -base for three-way.");
            if (!request.takeAll_.isEmpty() && (!request.base_.isEmpty() || (request.takeAll_ != "left" && request.takeAll_ != "right"))) return fail("Invalid directory selection.");
        }
        else if (request.mode_ == "merge")
        {
            if (request.output_.isEmpty() || !request.file3_.isEmpty()) return fail("Merge requires -output and does not accept -file3.");
            if (!request.takeAll_.isEmpty() && (!request.base_.isEmpty() || (request.takeAll_ != "left" && request.takeAll_ != "right"))) return fail("-takeall left|right is only valid for two-way merge.");
        }
        else if (!request.output_.isEmpty() || !request.takeAll_.isEmpty() || request.overwrite_ || request.dryRun_) return fail("Output/write options require -mode merge.");
        for (auto* path : {&request.file1_, &request.file2_, &request.file3_, &request.base_, &request.output_, &request.planOut_, &request.decisions_})
        {
            if (path->isEmpty()) continue;
            if (RemotePath(*path) && !remote::Parse(*path)) return fail(CompareRemoteError("name.invalid"));
            *path = ComparePath(*path);
        }
        if (!request.report_.isEmpty() && request.report_ != "-") {
            if (RemotePath(request.report_) && !remote::Parse(request.report_)) return fail(CompareRemoteError("name.invalid"));
            request.report_ = ComparePath(request.report_);
        }
        if (request.output_ == "-" || QFileInfo(request.output_).fileName() == "-") return fail("Merge output must be a file path.");
        if (!request.report_.isEmpty() && request.report_ != "-")
            for (const auto& path : {request.file1_, request.file2_, request.file3_, request.base_, request.output_, request.planOut_, request.decisions_})
                if (!path.isEmpty() && CompareKey(request.report_) == CompareKey(path)) return fail("Report path aliases an input/output.");
        for (const auto& artifact : {request.planOut_, request.decisions_})
        {
            if (artifact.isEmpty()) continue;
            if (QFileInfo(artifact).fileName() == "-") return fail("Decision plan requires a file path.");
            for (const auto& path : {request.file1_, request.file2_, request.file3_, request.base_, request.output_})
                if (!path.isEmpty() && CompareKey(artifact) == CompareKey(path)) return fail("Decision plan aliases an input/output.");
        }
        return result;
    }
}
