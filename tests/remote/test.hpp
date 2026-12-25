#pragma once
#include <QCoreApplication>
#include <QDebug>
#define CHECK(x)                                                                                                            \
    do                                                                                                                      \
    {                                                                                                                       \
        if (!(x))                                                                                                           \
        {                                                                                                                   \
            qCritical() << "check failed" << __LINE__ << #x;                                                                \
            return 1;                                                                                                       \
        }                                                                                                                   \
    } while (false)
