#pragma once

/// 모듈
#include "work.hpp"
#include "commonLibs/remote/client/links.hpp"

namespace hc::remote::peer
{
void Register(const QString& Config, Work& W);

// One SSH owner per registered computer, shared by all local client pipes.
class Link
{
public:
    Link(QString Config, QString Id);
    ~Link();
    void Post(std::shared_ptr<Work> Request);
    const LinkHealth& Health() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
