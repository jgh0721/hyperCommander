#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexClient.hpp"
/// 공통 라이브러리
#include "commonLibs/index/remotePipe.hpp"
#include "commonLibs/remote/client/client.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"
#include "commonLibs/remote/path/location.hpp"

namespace hc::remote
{
// Worker thread. Keep the control client alive while NativeIndex is open.
inline std::optional<QString> OpenIndexPipe(const std::shared_ptr<Client>& Control, const QString& Config,
    const QString& Pc, std::stop_token Stop = {})
{
    auto S = Scope::Current(Config);
    if (!Control || !S || !ValidId(Pc) || Stop.stop_requested()) return {};
    auto Reply = Control->Wait(Control->Submit({"index.query", Pc}), Stop);
    if (Reply.kind_ != Kind::Response) return {};
    auto Fields = Reply.Fields();
    auto Instance = Fields.value(2).toString();
    S->name_ += ".index." + Pc + "." + Instance;
    auto Name = S->Pipe().mid(9);
    if (Instance.isEmpty() || Name != Fields.value(1).toString() || !index::RemotePipe(Name)) return {};
    index::PipeLease::Remember(Name, {Control, [S, Instance](HANDLE File) { return VerifyBroker(File, *S, Instance); }});
    // Finish SSH negotiation before NativeIndex starts its 500 ms status call.
    if (!index::IndexClient(Name).Request(index::Message::Ping, {}, 30000, Stop)) return {};
    return Name;
}
}
