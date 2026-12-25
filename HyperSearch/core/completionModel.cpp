#include "stdafx.h"
#include "completionModel.hpp"

/// 모듈
#include "searchText.hpp"

namespace hc::search
{
    QList<index::SearchRequest> CountPlan::Requests() const
    {
        QList<index::SearchRequest> Result;
        if (method_ == Method::MediaStream) {
            // 태그 값은 첫 질의에 보내지 않는다. 공개 후보를 한 번 받아 후보별 식에 대조한다.
            index::SearchRequest Request{stream_.expression_, "props", scope_};
            Request.sdkFlags_ = stream_.options_;
            Result.append(Request);
        } else if (method_ == Method::Totals) {
            for (const auto& Candidate : candidates_) {
                const auto& Q = Candidate.query_;
                index::SearchRequest Request{Q.expression_, Q.Match(), scope_, 0, Limit};
                Request.sdkFlags_ = Q.options_;
                Result.append(Request);
            }
        }
        // VisibleRows는 표시 허가가 난 행만 센다. 서버의 필터 전 total은 쓰지 않는다.
        return Result;
    }

    QString CountPlan::Display(qsizetype Count, bool Exhausted) const
    {
        return text::Count.arg(QString::number(Count) + (Exhausted ? "" : "+"));
    }

    std::optional<Range> Suggestions::Selectable() const
    {
        for (const auto& Item : items_)
            if (!Item.disabled_) return replacement_;
        return {};
    }

    QString Suggestions::Apply(const QString& Source, const Completion& Choice) const
    {
        if (Choice.disabled_ || !Choice.jumpPath_.isEmpty()) return Source;
        if (Choice.whole_) return Choice.insert_;
        auto Updated = Source;
        auto Insert = Choice.insert_;
        if (Insert.endsWith(' ') && replacement_.End() < Source.size() && Source[replacement_.End()].isSpace())
            Insert.chop(1);
        return Updated.replace(replacement_.start_, replacement_.length_, Insert);
    }

    namespace
    {
        QString tagLabel(const QString& Id)
        {
            if (Id == "tag.photo.camera") return text::Camera;
            if (Id == "tag.video.codec") return text::Codec;
            if (const auto* Key = index::FindQueryKey(QStringView(Id).sliced(4))) return Key->label_.toString();
            return Id.mid(4);
        }

        QString quoted(const QString& S)
        {
            return S.contains(QRegularExpression(R"([\s|])")) ? '"' + S + '"' : S;
        }

        // Windows 기본 정렬과 시안의 ko 정렬은 라틴 문자와 한글의 선후가 다르다.
        // 경로의 공통 접두 뒤에서 기호, 숫자, 한글, 라틴 순을 먼저 적용한다.
        bool koreanLess(const QString& A, const QString& B, const QCollator& Collator)
        {
            const auto Rank = [](QChar C) {
                if (C.isDigit()) return 1;
                if (C.script() == QChar::Script_Hangul) return 2;
                return C.isLetter() ? 3 : 0;
            };
            const auto Common = std::min(A.size(), B.size());
            for (qsizetype I = 0; I < Common; ++I) {
                if (A[I].toCaseFolded() == B[I].toCaseFolded()) continue;
                const auto L = Rank(A[I]), R = Rank(B[I]);
                if (L != R) return L < R;
                const auto Order = Collator.compare(QStringView(A).sliced(I, 1), QStringView(B).sliced(I, 1));
                if (Order) return Order < 0;
                return A[I].toCaseFolded() < B[I].toCaseFolded();
            }
            return A.size() < B.size();
        }

        struct KeyHint {
            index::QueryKey key_;
            QString hint_, example_;
        };

        void suggestKeys(const QString& Body, const QString& Neg, const CompletionInput& In, QList<Completion>& Items)
        {
            using K = index::QueryKey;
            const auto Add = [&](const QString& Group, const QString& Key, const QString& Hint, const QString& Example = {}) {
                if (!Key.startsWith(Body, Qt::CaseInsensitive)) return;
                const auto* Entry = index::FindQueryKey(QStringView(Key).chopped(Key.endsWith(':') ? 1 : 0));
                if (!In.tagsAvailable_ && (Key.startsWith("tag.") || (Entry && Entry->key_ == K::Tag))) {
                    Items.append({Group, text::Condition, Key, text::TagUnsupported, {0, Body.size()}, {}, {}, true});
                    return;
                }
                const auto Desc = Example.isEmpty() ? Hint : Hint + "  ·  " + Example;
                Items.append({Group, text::Condition, Neg + Key, Desc, {Neg.size(), Body.size()}, Neg + Key, {}, false, false, true});
            };
            if (Body.startsWith("tag.", Qt::CaseInsensitive)) {
                if (!Neg.isEmpty()) return;
                // Main의 대표 필드 순서를 먼저 사용한다. 더 구체적으로 입력한 나머지 ID도 스키마에서 찾는다.
                const auto Offer = [&](const QString& Id) {
                    if (In.fields_.isEmpty() || In.fields_.contains(Id)) Add(text::Media, Id + ':', tagLabel(Id));
                };
                for (const auto& Id : QStringList{"tag.title","tag.artist","tag.album","tag.year","tag.rating",
                    "tag.photo.camera","tag.video.codec"}) Offer(Id);
                if (!Items.empty()) return;
                for (const auto& Field : tag::Schema) {
                    Offer(QString::fromLatin1(Field.id_.data(), Field.id_.size()));
                    if (Items.size() == 7) break;
                }
                return;
            }
            // 표시 순서와 예제만 여기 둔다. 키의 실제 철자, 별칭, 타입은 QueryKeys가 결정한다.
            const KeyHint Order[] = {
                {K::Extension, {}, "ext:pdf;docx"}, {K::Size, {}, "size:>10mb"}, {K::Date, {}, "dm:thisweek"},
                {K::Path, text::PathHint, text::PathExample}, {K::Parent, text::ParentHint, text::ParentExample},
                {K::Name, text::NameHint}, {K::File, text::FileHint}, {K::Folder, text::FolderHint},
                {K::Attributes, text::AttributeHint, "attrib:h"}, {K::Word, text::WordHint}, {K::Exact, text::ExactHint},
                {K::Starts, text::StartsHint}, {K::Ends, text::EndsHint}, {K::Case}, {K::Regex}
            };
            for (const auto& H : Order)
                for (const auto& Entry : index::QueryKeys)
                    if (Entry.key_ == H.key_) Add(text::Condition, Entry.name_ + QString(":"),
                        H.hint_.isEmpty() ? Entry.label_.toString() : H.hint_, H.example_);
            Add(text::Condition, "content:", text::ContentHint);
            if (Neg.isEmpty()) {
                for (const auto& Entry : index::QueryKeys) {
                    if (Entry.key_ != K::Tag) continue;
                    const auto Name = QString(Entry.name_);
                    if (Name.endsWith('.')) Add(text::Condition, Name, text::TagIds, "tag.photo.camera:");
                    else Add(text::Condition, Name + ':', text::Media + " · " + Entry.label_.toString(),
                        Name == "artist" ? text::ArtistExample : Name == "year" ? "year:>2020" : Name == "rating" ? "rating:>=4" : "");
                }
            }
            if (Items.size() > 4) Items.resize(4);
        }

        void suggestWords(const CompletionInput& In, Suggestions& Out, const QString& Body, const QString& Neg)
        {
            auto& Items = Out.items_;
            const auto& Recent = In.history_.Recent();
            if (Body.isEmpty()) {
                if (!Neg.isEmpty()) return;
                for (const auto& H : Recent.mid(0, 3))
                    Items.append({text::Recent, text::HistoryBadge, H, {}, {}, H});
                for (qsizetype I = 0; I < In.history_.Saved().size(); ++I) {
                    const auto& S = In.history_.Saved()[I];
                    Items.append({text::Saved, text::SavedBadge, S.name_ + "  " + S.query_, {}, {}, S.query_, {}, false, true});
                    Items.last().savedIndex_ = I;
                }
                return;
            }
            suggestKeys(Body, Neg, In, Items);
            int Remaining = 2;
            for (const auto& H : Recent) {
                const auto At = H.indexOf(Body, 0, Qt::CaseInsensitive);
                if (At < 0 || !H.compare(In.source_, Qt::CaseInsensitive)) continue;
                Items.append({text::Recent, text::HistoryBadge, H, {}, {At, Body.size()}, H, {}, false, true});
                if (!--Remaining) break;
            }
            if (!In.shortcuts_) return;
            const auto Q = ParseQuery(In.source_, In.options_);
            if (!Q.Valid() || Q.Media()) return;
            const index::SearchExpression Test(Q.expression_, true, {}, In.options_);
            const bool Initials = !(In.options_ & index::DisableInitials);
            const bool Cho = Initials && std::any_of(Body.begin(), Body.end(), [](QChar C) { return quickfind::ChoseongIndex(C) >= 0; });
            const QRegularExpression Pattern(quickfind::KoreanSearchPattern(Body, {}, -1, Initials),
                In.options_ & index::MatchCase ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
            Remaining = 3;
            for (const auto& Row : In.rows_) {
                const auto Name = FileName(Row.path_);
                if (!Test.Matches(Name, Row)) continue;
                const auto Match = Pattern.match(Name);
                const auto Dir = QDir::toNativeSeparators(Row.path_.left(Row.path_.size() - Name.size() - 1));
                const Range Hit = Match.hasMatch() && Neg.isEmpty() ? Range{Match.capturedStart(), Match.capturedLength()} : Range{};
                Items.append({Cho ? text::InitialJump : text::Jump, text::File, Name, Dir, Hit, {}, Row.path_});
                Items.last().jumpSource_ = Row.source_;
                if (!--Remaining) break;
            }
        }

        QStringList previousValues(const CompletionInput& In, const index::QueryKeyInfo* Key)
        {
            QStringList Values;
            const auto Read = [&](const QString& Source) {
                const auto Q = ParseQuery(Source);
                for (const auto& T : Q.tokens_)
                    if (index::FindQueryKey(T.key_) == Key) Values.append(T.value_);
            };
            for (const auto& R : In.history_.Recent()) Read(R);
            for (const auto& S : In.history_.Saved()) if (!S.content_) Read(S.query_);
            return Values;
        }

        void suggestValues(const CompletionInput& In, Suggestions& Out, const QString& Key,
            const QString& Value, const QString& Neg)
        {
            const auto* Entry = index::FindQueryKey(Key);
            const auto Prefix = Neg + Key + ":";
            auto& Items = Out.items_;
            const auto Field = FieldId(Key);
            if (Key == "content") {
                Items.append({text::Content, text::Mode, Prefix + Value, text::Phrase, {}, {}, {}, true});
                return;
            }
            if (!Entry || (Entry->key_ == index::QueryKey::Tag && (Field.isEmpty() || !Neg.isEmpty()))) {
                const auto Hint = Key == "dc" || Key == "da" ? text::BadDateKey : Key == "tag" ? text::BadTag : text::BadKey;
                Items.append({text::Condition, text::Error, Key + ':', Hint, {}, {}, {}, true});
                return;
            }
            const auto Previous = Entry->key_ == index::QueryKey::Tag ? QStringList{} : previousValues(In, Entry);
            const auto Add = [&](const QString& Group, const QString& Candidate, const QString& Hint,
                const QString& Head = {}, qsizetype MatchAt = 0) {
                const auto Label = Prefix + Head + Candidate;
                if (Items.size() >= 7 || Candidate.contains('"') || Candidate.isEmpty()) return;
                for (const auto& Item : Items) if (!Item.label_.compare(Label, Qt::CaseInsensitive)) return;
                const auto N = Value.size() - Head.size();
                if (MatchAt < 0 || Candidate.mid(MatchAt, N).compare(Value.mid(Head.size()), Qt::CaseInsensitive)) return;
                const bool Path = Entry->argument_ == index::QueryArgument::Path;
                const bool Ext = Entry->key_ == index::QueryKey::Extension;
                const auto Insert = Prefix + quoted(Head + Candidate) + (Ext ? "" : " ");
                if (!ParseQuery(Insert.trimmed()).Valid()) return;
                Items.append({Group, Path ? text::Folder : text::Value, Label, Hint,
                    {Prefix.size() + Head.size() + MatchAt, N}, Insert});
            };
            QCollator Collator{QLocale(QLocale::Korean)};
            Collator.setCaseSensitivity(Qt::CaseInsensitive);
            using K = index::QueryKey;
            switch (Entry->key_) {
            case K::Tag: {
                if (!In.tagsAvailable_) {
                    Items.append({text::MediaValues, text::Condition, Prefix, text::TagUnsupported, {}, {}, {}, true});
                    break;
                }
                Out.counts_.tagPrefix_ = Value;
                auto Values = In.tagValues_.value(Field);
                Values.removeDuplicates();
                std::sort(Values.begin(), Values.end(), [&](const QString& A, const QString& B) {
                    return Field == "tag.year" || Field == "tag.rating" ? A.toLongLong() > B.toLongLong() : koreanLess(A, B, Collator);
                });
                if (Field == "tag.rating" && Value.isEmpty()) Values.prepend(">=4");
                if (Field == "tag.year" && Value.isEmpty()) Values.append(">2020");
                for (const auto& V : Values) Add(text::MediaValues, V, tagLabel(Field));
                break;
            }
            case K::Extension: {
                const auto Cut = std::max(Value.lastIndexOf(';'), Value.lastIndexOf(',')) + 1;
                const auto Head = Value.left(Cut);
                const QRegularExpression Delimiter("[;,]");
                const auto Existing = Head.toLower().split(Delimiter);
                QHash<QString, int> Frequency;
                const auto Rest = In.source_.left(Out.replacement_.start_) + In.source_.mid(Out.replacement_.End());
                const auto Q = ParseQuery(Rest, In.options_);
                const index::SearchExpression Test(Q.expression_, true, {}, In.options_);
                for (const auto& Row : In.rows_) {
                    const auto Name = FileName(Row.path_);
                    const auto Dot = Name.lastIndexOf('.');
                    if (Dot < 0 || (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY)) continue;
                    auto& N = Frequency[Name.mid(Dot + 1).toLower()];
                    if (Test.Matches(Name, Row)) ++N;
                }
                const auto Include = [&](const QString& Values) {
                    for (const auto& V : Values.toLower().split(Delimiter, Qt::SkipEmptyParts)) Frequency[V] += 0;
                };
                for (const auto& G : In.facets_) if (G.enabled_)
                    for (const auto& O : G.options_) if (O.enabled_ && O.expression_.startsWith("ext:")) Include(O.expression_.mid(4));
                for (const auto& V : Previous) Include(V);
                auto Keys = Frequency.keys();
                std::sort(Keys.begin(), Keys.end(), [&](const QString& A, const QString& B) {
                    return Frequency[A] != Frequency[B] ? Frequency[A] > Frequency[B] : A < B;
                });
                for (const auto& V : Keys)
                    if (!Existing.contains(V)) Add(text::Extensions, V, text::ExtensionHint, Head);
                break;
            }
            case K::Parent: case K::Path: {
                QSet<QString> Dirs;
                for (const auto& Row : In.rows_) {
                    auto Dir = QDir::toNativeSeparators(Row.path_);
                    for (auto J = Dir.lastIndexOf('\\'); J > 2; J = Dir.lastIndexOf('\\')) {
                        Dir.truncate(J);
                        if (Dirs.contains(Dir)) break;
                        Dirs.insert(Dir);
                    }
                }
                for (const auto& V : Previous) Dirs.insert(V);
                auto Paths = Dirs.values();
                std::sort(Paths.begin(), Paths.end(), [&](const auto& A, const auto& B) { return koreanLess(A, B, Collator); });
                const bool Path = Entry->key_ == K::Path;
                for (const auto& V : Paths)
                    Add(Path ? text::Paths : text::Folders, V, {}, {}, Path ? V.indexOf(Value, 0, Qt::CaseInsensitive) : 0);
                break;
            }
            case K::Date: case K::Attributes: case K::Size: {
                const bool Date = Entry->key_ == K::Date, Attr = Entry->key_ == K::Attributes;
                const auto Group = Date ? text::Dates : Attr ? text::Attributes : text::Sizes;
                const auto AddSimple = [&](const QString& V, const QString& Hint) {
                    if (Attr && Value.contains(V, Qt::CaseInsensitive)) return;
                    Add(Group, V, Hint, Attr ? Value : QString{});
                };
                auto Defaults = DefaultFacets();
                const auto ForGroup = [&](const Facets& Groups, bool Primary) {
                    for (const auto& G : Groups) {
                        if (!G.enabled_ || index::FindQueryKey(G.key_) != Entry) continue;
                        for (const auto& O : G.options_) {
                            if (!O.enabled_) continue;
                            const auto V = O.expression_.section(':', 1);
                            if (!Primary && !O.expression_.contains(' ')) AddSimple(V, O.label_);
                            if (!Primary) continue;
                            if (Date) {
                                AddSimple(V, O.label_);
                                if (V == "today") AddSimple("yesterday", text::Yesterday);
                                if (V == "thisweek") AddSimple("lastweek", text::LastWeek);
                                if (V == "thismonth") AddSimple("last7days", text::LastSeven);
                            } else if (Attr) AddSimple(V, O.label_);
                        }
                    }
                };
                ForGroup(Defaults, true);
                if (Attr) {
                    AddSimple("a", text::ArchiveBit);
                    AddSimple("d", text::Folder);
                } else if (!Date) {
                    AddSimple(">1mb", text::SizeAbove.arg("1 MB"));
                    AddSimple("<10kb", text::SizeBelow.arg("10 KB"));
                    AddSimple("1mb..16mb", text::SizeRange);
                    AddSimple(">128mb", text::SizeAbove.arg("128 MB"));
                    AddSimple(">1gb", text::SizeAbove.arg("1 GB"));
                } else {
                    const auto Now = QDate::currentDate();
                    AddSimple(Now.toString("yyyy-MM"), Now.toString(text::YearMonth));
                }
                ForGroup(In.facets_, false);
                for (const auto& V : Previous) AddSimple(V, Entry->label_.toString());
                break;
            }
            default: break;
            }
        }
    }

    Suggestions Suggest(const CompletionInput& In)
    {
        Suggestions Out;
        const auto& Source = In.source_;
        const auto Cursor = In.cursor_ < 0 ? Source.size() : std::min(Source.size(), In.cursor_);
        Out.replacement_ = Replacement(Source, Cursor);
        auto& Plan = Out.counts_;
        Plan.scope_ = In.scope_;
        Plan.visibleOnly_ = In.hideInaccessible_;
        Plan.generation_ = In.generation_;
        if (In.composing_ || In.limit_ <= 0 || Source.size() > 4096 || (In.options_ & index::MatchRegex)
            || ((In.content_ || Source.trimmed().startsWith("content:", Qt::CaseInsensitive)) && !In.forced_)) return Out;
        auto Body = Source.mid(Out.replacement_.start_, Cursor - Out.replacement_.start_);
        const QString Neg = Body.startsWith('!') ? "!" : "";
        Body.remove(0, Neg.size());
        const auto Colon = Body.indexOf(':');
        if (Colon > 1) suggestValues(In, Out, Body.left(Colon).toLower(), Body.mid(Colon + 1).remove('"'), Neg);
        else suggestWords(In, Out, Body, Neg);
        if (Out.items_.size() > In.limit_) Out.items_.resize(In.limit_);
        for (qsizetype I = 0; I < Out.items_.size(); ++I) {
            auto& Item = Out.items_[I];
            Item.cursor_ = Item.disabled_ || !Item.jumpPath_.isEmpty() ? Cursor :
                (Item.whole_ ? 0 : Out.replacement_.start_) + Item.insert_.size();
            if (Item.disabled_ || !In.showCounts_ || (Item.badge_ != text::Value && Item.badge_ != text::Folder)
                || Plan.candidates_.size() >= CountPlan::MaxCandidates) continue;
            const auto Q = ParseQuery(Out.Apply(Source, Item).trimmed(), In.options_);
            if (!Q.Valid() || Q.content_) continue;
            Plan.candidates_.append({I, Q});
            if (Q.Media()) {
                Plan.method_ = CountPlan::Method::MediaStream;
                Plan.stream_ = ParseQuery((Source.left(Out.replacement_.start_) + Source.mid(Out.replacement_.End())).trimmed(), In.options_);
            } else Plan.method_ = In.hideInaccessible_ ? CountPlan::Method::VisibleRows : CountPlan::Method::Totals;
        }
        return Out;
    }
}
