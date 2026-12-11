#pragma once

#include <QByteArray>
#include <QString>
#include "Flx10ConnectionPolicy.h"

#include <memory>

class Flx10WindowsHidTransport final
{
public:
    Flx10WindowsHidTransport();
    ~Flx10WindowsHidTransport();
    static QString deviceSignature();
    static bool hasAudioOutput();
    bool open(QString& error, flx10::ConnectionFailure& failure);
    int write(const QByteArray& packet, int& transferred);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
