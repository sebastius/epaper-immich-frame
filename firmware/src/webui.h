// Webinterface: instellingen en status, via het eigen wifipunt (met captive portal) of via
// het thuisnetwerk.
#pragma once
#include <Arduino.h>

#include "settings.h"

namespace webui {

struct Status {
  String lastResult = "nog geen foto opgehaald";
  bool lastOk = false;
  uint32_t lastMillis = 0;
  float batteryVolts = 0;   // 0 = onbekend
  String activity;          // waar de lijst nu mee bezig is ("" = niets)
  String photoId;           // Immich-id van de foto op het scherm ("" = geen foto)
  String photoName, photoDate;
};

// Routes registreren en de server starten in een eigen taak (eenmalig), zodat de pagina
// ook reageert terwijl de lijst een foto ophaalt of het scherm ververst.
void begin(Settings *settings, Status *status);

// De status wordt door twee taken gebruikt: wijzigen alleen tussen lock() en unlock().
void lock();
void unlock();

// De JPEG van de foto op het scherm, voor de pagina. publishPhoto neemt het geheugen over
// (malloc/heap_caps_malloc); dropPhoto geeft het vrij (vóór een nieuwe download, want het
// geheugen is dan nodig).
void publishPhoto(uint8_t *jpeg, size_t len);
void dropPhoto();

// Eigen wifipunt aan/uit (met DNS die alles naar de lijst stuurt).
void startAccessPoint();
void stopAccessPoint();
bool accessPointActive();

// Wordt true na "Opslaan" (herstart nodig) of "Nu een nieuwe foto"; lezen zet ze terug.
bool takeRestartRequest();
bool takeFetchRequest();

}  // namespace webui
