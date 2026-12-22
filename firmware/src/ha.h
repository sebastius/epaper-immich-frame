// Home Assistant via MQTT (met MQTT discovery): knoppen, status, de foto en de beeld-
// instellingen verschijnen als één apparaat. Draait in de taak van de webinterface.
#pragma once
#include <Arduino.h>

#include "settings.h"
#include "webui.h"

namespace ha {

void begin(Settings *settings, webui::Status *status);

// Regelmatig aanroepen vanuit de webtaak (zonder de lock vast).
void loop();

// Voor de webpagina, bijv. "verbonden met broker.example" of "uit".
String statusText();

// true als er niets meer te versturen is (of MQTT uit staat / niet bereikbaar is): dan mag de
// lijst in de zuinige stand gaan slapen.
bool settled();

}  // namespace ha
