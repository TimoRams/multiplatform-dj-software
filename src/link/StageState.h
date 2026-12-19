#pragma once
#include <QMap>
#include <QTcpSocket>
#include <QTimer>
#include <QVariantMap>

namespace djlink
{
// Read-only StageLinQ directory and StateMap subscription. No player control.
class StageState : public QObject
{
public:
    StageState(QObject* parent, QHostAddress host, quint16 port);
    QMap<int, QVariantMap> decks;
    QString status;
    bool ended = false;

private:
    void directoryData();
    void stateData();
    void failed();
    QHostAddress host;
    QTcpSocket directory, state;
    QByteArray token, services, frames;
    QTimer timeout;
};
}
