#pragma once

/// 모듈
#include "HyperSearch/runtime/multiIndexSession.hpp"
#include "HyperSearch/runtime/searchSession.hpp"
#include "commonLibs/storage/storage.hpp"
#include "commonLibs/index/nameOrder.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QElapsedTimer>
#include <QThread>
#include <array>

namespace hc::remote::test
{
// Exercise the runtime cursors against the same isolated index, once directly
// and once over SSH. Compare the union independently of arrival order.
inline int mergeChecks(const std::shared_ptr<Client>& Control, const QString& Pc, const QString& Config,
    const QString& Pipe, const QString& Allowed)
{
    using namespace hc::search;
    using namespace hc::index;
    auto Wait = [](auto Ready) {
        QDeadlineTimer Deadline(15000);
        while (!Ready() && !Deadline.hasExpired()) {
            QCoreApplication::processEvents();
            QThread::msleep(1);
        }
        return Ready();
    };
    SearchInput Input{ParseQuery("extra"), Allowed};
    auto Local = NativeIndex(Pipe, Config);
    auto Other = PeerIndex(Control, Config, Pc);
    IndexSession Baseline(Local);
    MultiIndexSession M;
    QElapsedTimer Clock;
    auto Time = [&](bool Single) {
        Clock.start();
        IndexSession* S = &Baseline;
        if (Single) {
            M.Search(Input, {{{}, Local}}, 0);
            S = M.LocalOnly();
        } else S->Search(Input, 0);
        if (!S || !Wait([&] {
            if (S->Status() == IndexSession::State::Results && !S->Cache().Complete()) S->Next();
            return S->Cache().Complete();
        })) return qint64(-1);
        return Clock.nsecsElapsed();
    };
    QList<qint64> Before, After;
    for (int I = 0; I < 6; ++I) {
        Before << Time(false);
        After << Time(true);
        CHECK(Before.last() >= 0 && After.last() >= 0);
        CHECK(M.Size() == 1001 && Baseline.Cache().Total() == 1001);
        for (int J = 0; J < 1001; ++J)
            CHECK(M.At(J).path_ == Baseline.Cache().Rows().at(J).path_);
    }
    std::sort(Before.begin(), Before.end());
    std::sort(After.begin(), After.end());
    qInfo() << "1001 local rows ns before/after" << Before << After;
    // Stop at the viewport and pull one page from the earliest source boundary.
    auto Drain = [&] {
        return Wait([&] {
            if (M.CanNext()) M.Next();
            return M.Complete();
        });
    };
    for (auto Column : {SortColumn::Name, SortColumn::Path, SortColumn::Size, SortColumn::Modified}) {
        for (bool Descending : {false, true}) {
            auto Calls = std::make_shared<std::array<std::atomic<int>, 2>>();
            auto Many = [Calls](int Side) -> OpenIndex {
                return [=] {
                    return [=](Operation, const SearchInput& Q, ResultCache::Ticket T, std::stop_token) {
                        ++(*Calls)[Side];
                        IndexReply Reply;
                        SearchPage Page{100000, {}, 1};
                        for (quint32 J = T.offset_; J < T.offset_ + T.limit_; ++J) {
                            auto K = (Q.descending_ ? 99999 - J : J) * 2 + Side;
                            auto N = QString::number(K);
                            auto Path = Q.sort_ == SortColumn::Path ? "C:/d" + N + "/file" : "C:/item" + N;
                            Page.rows_.append(SearchRow{Path, K, K, 0});
                        }
                        Reply.page_ = std::move(Page);
                        return Reply;
                    };
                };
            };
            auto Large = Input;
            Large.sort_ = Column;
            Large.descending_ = Descending;
            M.Search(Large, {{{}, Many(0)}, {Pc, Many(1)}}, 0);
            CHECK(Wait([&] { return M.Size() >= 2000; }));
            QCoreApplication::processEvents();
            CHECK(M.Size() == 2000 && (*Calls)[0] == 1 && (*Calls)[1] == 1 && M.CanNext());
            // The other computer may still place a row after the 1999th one.
            CHECK(M.Ready() == 1999 && M.TakeChanged() < 1999);
            M.Next();
            CHECK(Wait([&] { return M.Size() >= 3000; }));
            const int First = Descending ? 1 : 0;
            CHECK(M.Size() == 3000 && (*Calls)[First] == 2 && (*Calls)[1 - First] == 1);
            CHECK(M.Ready() == 2000 && M.TakeChanged() >= 1999);
            if (First == 1 && Column == SortColumn::Name) {
                M.SetConnected(Pc, false);
                M.SetConnected(Pc, true);
                CHECK(Wait([&] { return !M.Stale(0); }));
                CHECK(M.Size() == 3000 && (*Calls)[1] == 4 && (*Calls)[0] == 1 && M.Ready() == 2000);
            }
            CHECK(Drain() && !M.CanNext() && M.Size() == 200000 && M.Ready() == 200000);
            for (int J = 0; J < M.Size(); ++J)
                CHECK(M.At(J).size_ == quint64(Descending ? 199999 - J : J));
        }
    }
    M.Search(Input, {{{}, Local}, {Pc, Other}}, 0);
    CHECK(Drain());
    CHECK(!M.LocalOnly() && M.Size() == 2002 && M.Total() == 2002);
    for (int I = 0; I < 1001; ++I) {
        CHECK(M.At(2 * I).path_ == Baseline.Cache().Rows().at(I).path_);
        CHECK(M.At(2 * I + 1).path_ == M.At(2 * I).path_);
        CHECK(M.Key(2 * I).pc_.isEmpty() && M.Key(2 * I + 1).pc_ == Pc);
    }
    FacetCounter F(DefaultFacets());
    auto Single = F.Count(Baseline.Cache().Rows(), true);
    auto Counts = M.Count(F);
    CHECK(!Counts.partial_ && Counts.rows_.size() == 2002);
    for (auto G = Single.counts_.cbegin(); G != Single.counts_.cend(); ++G)
        for (auto V = G->cbegin(); V != G->cend(); ++V)
            CHECK(Counts.counts_[G.key()][V.key()] == 2 * V.value());
    auto Pinned = M.Key(1001);
    M.Remember(1001, 501, 5);
    auto LocalView = M.Session({})->Cache().View();
    CHECK(Control->Wait(Control->Submit({"close", Pc})).kind_ == Kind::Response);
    M.SetConnected(Pc, false);
    CHECK(M.Stale(1001) && !M.Stale(1000) && M.Size() == 2002 && M.Count(F).partial_);
    M.SetConnected(Pc, true);
    CHECK(Wait([&] { return M.Complete(); }));
    CHECK(M.Size() == 2002 && !M.Stale(1001) && M.Selected() == 1001 && M.Key(1001) == Pinned);
    CHECK(M.Top() == 501 && M.Inset() == 5 && M.Session({})->Cache().View() == LocalView);
    auto Opens = std::make_shared<std::atomic<int>>(0);
    auto Delay = std::make_shared<std::atomic<bool>>(true);
    auto Fixture = [=](bool Late) -> OpenIndex {
        return [=] {
            if (!Late) ++*Opens;
            return [=](Operation, const SearchInput&, ResultCache::Ticket, std::stop_token Stop) {
                while (Late && Delay->load() && !Stop.stop_requested()) QThread::msleep(1);
                IndexReply R;
                R.stats_["nameOrderVersion"] = QString::number(order::KeyVersion() + 1);
                R.page_ = Late ? SearchPage{2, {{"C:/item10", 3, 5, 0}, {"C:/item2", 1, 8, 0}}, 1}
                    : SearchPage{1, {{"C:/item3", 2, 6, 0}}, 2};
                return R;
            };
        };
    };
    M.Search(Input, {{{}, Fixture(false)}, {Pc, Fixture(true)}}, 0);
    CHECK(Wait([&] { return M.Size() == 1; }));
    M.Remember(0, 0, 7);
    *Delay = false;
    CHECK(Wait([&] { return M.Complete(); }));
    CHECK(M.Size() == 3 && M.At(0).path_ == "C:/item2" && M.At(2).path_ == "C:/item10");
    CHECK(M.Selected() == 1 && M.Top() == 1 && M.Inset() == 7);
    M.SetConnected(Pc, false);
    CHECK(M.Size() == 3 && M.Stale(0) && !M.Stale(1) && M.Stale(2));
    M.SetConnected(Pc, true);
    CHECK(Wait([&] { return M.Complete(); }));
    CHECK(M.Size() == 3 && !M.Stale(0) && *Opens == 1);
    Input.descending_ = true;
    Input.sort_ = SortColumn::Modified;
    M.Search(Input, {{{}, Fixture(false)}, {Pc, Fixture(true)}}, 0);
    CHECK(Wait([&] { return M.Complete(); }));
    CHECK(M.At(0).modified_ == 8 && M.At(1).modified_ == 6 && M.At(2).modified_ == 5);
    M.Cancel();
    CHECK(M.Size() == 0);

    // The search window's session over the same two indexers.
    auto Access = MakePeerAccess(Config, {}, Control);
    Access.computers_ = [Pc] { return QList<PeerComputer>{{Pc, "Other"}}; };
    Access.checkMs_ = 200;
    SearchSession S(Local, Access);
    S.SetVisible(true);
    using Link = SearchSession::Pc::Link;
    const auto Number = S.Number(Pc);
    auto All = [&] {
        return Wait([&] {
            if (S.Status() == IndexSession::State::Results && !S.Cache().Complete()) S.Next();
            return S.Status() == IndexSession::State::Results && S.Cache().Complete() && S.Find(Number)->link_ == Link::Ready;
        });
    };
    Input = {ParseQuery("extra")};
    S.SetScope({false, {{{}, Allowed}, {Pc, Allowed}}});
    S.Search(Input, 0);
    CHECK(S.Many() && All());
    auto Rows = S.Cache().Rows();
    CHECK(Rows.size() == 2002 && S.Cache().Total() == 2002);
    for (int I = 0; I < 1001; ++I)
        CHECK(Rows[2 * I].path_ == Rows[2 * I + 1].path_ && !Rows[2 * I].source_ && Rows[2 * I + 1].source_ == Number);
    CHECK(S.Connected(Pc) && S.Volumes(Pc).size() == 1 && S.Find(Number)->elapsed_ >= 0);
    // A dropped connection keeps every row, and only the other computer is asked again.
    const auto Own = S.Stats();
    CHECK(Control->Wait(Control->Submit({"close", Pc})).kind_ == Kind::Response);
    int Fewest = 2002;
    auto Watch = QObject::connect(&S, &SearchSession::changed, [&] { Fewest = std::min(Fewest, int(S.Cache().Rows().size())); });
    S.Reconnect(Pc);
    CHECK(S.Find(Number)->link_ == Link::Retrying && All());
    CHECK(Fewest == 2002 && S.Cache().Rows().size() == 2002 && S.Stats() == Own);
    QObject::disconnect(Watch);
    // Previews read the other computer's file, never the local file at the same path.
    const auto Shown = PeerUri(Pc, Allowed + "/needle-0.txt");
    auto Source = Access.document_(Shown, {});
    CHECK(Source && !Access.document_(PeerUri(Pc, Allowed), {}) && !Access.document_(PeerUri(Pc, Allowed + "/none"), {}));
    CHECK(Access.explain_(Pc, {}) == PeerFault::IndexOff);
    CHECK(Access.explain_("99999999-9999-4999-8999-999999999999", {}) != PeerFault::None);
    // Only this computer: the plain session, with no combined list in between.
    S.SetScope({false, {{{}, Allowed}}});
    S.Search(Input, 0);
    CHECK(!S.Many());
    CHECK(Wait([&] {
        if (S.Status() == IndexSession::State::Results && !S.Cache().Complete()) S.Next();
        return S.Cache().Complete();
    }));
    CHECK(S.Cache().Total() == 1001 && !S.Cache().Rows().last().source_);
    return 0;
}
}
