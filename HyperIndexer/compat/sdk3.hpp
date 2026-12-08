#pragma once
#include "resultSnapshot.hpp"
#include "service/connectionQuota.hpp"
#include <array>
#include <thread>

namespace hc::index::compat
{
    class Sdk3
    {
    public:
        explicit Sdk3(IndexCatalog& Catalog, bool Service) : catalog_(Catalog), service_(Service) {}
        ~Sdk3();
        bool Start(const QString& Instance);
    private:
        void run(HANDLE Pipe);
        bool transfer(HANDLE Pipe, char* Data, quint32 Size, bool Write);
        IndexCatalog& catalog_;
        bool service_;
        service::ConnectionQuota quota_;
        HANDLE stopEvent_ = nullptr;
        std::atomic_bool stop_ = false;
        std::vector<HANDLE> pipes_;
        std::vector<std::thread> threads_;
    };
}
