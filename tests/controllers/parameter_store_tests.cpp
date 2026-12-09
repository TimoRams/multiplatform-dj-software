#include "controllers/midi/ParameterStore.h"

#include <iostream>

namespace {

bool require(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

} // namespace

int main()
{
    bool ok = true;
    ParameterStore store;

    for (const auto& deck : {QStringLiteral("deckA"), QStringLiteral("deckB"),
                             QStringLiteral("deckC"), QStringLiteral("deckD")}) {
        ok &= require(store.getParameter(deck + QStringLiteral("_vol")) == 1.0f,
                      "channel faders default to unity before passive hardware moves");
        for (const auto& suffix : {QStringLiteral("_gain"), QStringLiteral("_eqHigh"),
                                   QStringLiteral("_eqMid"), QStringLiteral("_eqLow"),
                                   QStringLiteral("_filter")}) {
            ok &= require(store.getParameter(deck + suffix) == 0.5f,
                          "gain, EQ and filter start at their normalized centre");
        }
    }
    ok &= require(store.getParameter(QStringLiteral("crossfader")) == 0.5f,
                  "crossfader starts centered");
    ok &= require(store.getParameter(QStringLiteral("master_level")) == 0.8f
                  && store.getParameter(QStringLiteral("headphone_mix")) == 0.5f
                  && store.getParameter(QStringLiteral("headphone_level")) == 0.5f,
                  "monitoring controls start at master 80%, cue mix centre and headphone unity");

    int changes = 0;
    QString changedId;
    float changedValue = -1.0f;
    QObject::connect(&store, &ParameterStore::parameterChanged,
                     [&changes, &changedId, &changedValue](const QString& id, float value)
    {
        ++changes;
        changedId = id;
        changedValue = value;
    });

    store.setParameter(QStringLiteral("new_zero_control"), 0.0f);
    ok &= require(changes == 1
                  && changedId == QStringLiteral("new_zero_control")
                  && changedValue == 0.0f,
                  "the first real zero-valued hardware event is emitted");
    store.setParameter(QStringLiteral("new_zero_control"), 0.0f);
    ok &= require(changes == 1, "an unchanged established value remains deduplicated");

    return ok ? 0 : 1;
}
