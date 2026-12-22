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
  time_t nextAt = 0;        // volgende automatische foto (0 = onbekend)
  bool held = false;        // foto vastgehouden
  int batteryPercent = -1;  // -1 = onbekend
  String warning;           // gelukt, maar met een opmerking (bijv. ontbrekend API-recht)
  // Updates
  String updateLatest;      // nieuwste versie op GitHub ("" = nog niet gezocht)
  String updatePage;        // webpagina van die release
  String updateState;       // "geen update", "bezig: 40%", foutmelding, ...
  bool updateAvailable = false;
};

// Opdrachten van de pagina of MQTT voor de hoofdtaak (bitmasker, zie takeActions).
enum Action : uint8_t { NEVER_SHOW = 1, OTA_CHECK = 2, OTA_INSTALL = 4 };
void requestAction(uint8_t a);
uint8_t takeActions();

// Voorbeeld van de beeldinstellingen: de pagina vraagt erom met andere waarden, de
// hoofdtaak zet de huidige foto daarmee om en levert een BMP-bestand aan.
bool takePreviewRequest(Settings &s);   // s: de instellingen om mee om te zetten
void publishPreview(uint8_t *bmp, size_t len, const String &err);   // neemt het geheugen over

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

// Wordt true na "Opslaan" (herstart nodig) of "Nu een nieuwe foto"/"Vorige foto"; lezen zet ze terug.
bool takeRestartRequest();
bool takeFetchRequest(bool &previous);

// Na "Opslaan" van alleen beeld-/lijstinstellingen: opnieuw inlezen zonder herstart, en
// (als `rerender`) de huidige foto opnieuw omzetten.
bool takeApplyRequest(bool &rerender);

// Nieuwe instellingen bewaren en laten ingaan (herstart, opnieuw omzetten of meteen).
// Alleen aanroepen met de lock vast.
enum class Change { Restart, Rerender, Apply };
Change submitSettings(const Settings &s, const char *source);

// Zoals de knoppen op de pagina: nieuwe (of vorige) foto.
void requestFetch(bool previous);

// Voor MQTT: de JPEG op het scherm en een teller die bij elke nieuwe foto ophoogt.
// Alleen gebruiken met de lock vast.
const uint8_t *photoForPublish(size_t &len, uint32_t &version);

// De pagina met verzonnen gegevens (voor een screenshot in de README; serieel "PAGE").
String demoPage();

// De bewaarde JPEG (alleen te gebruiken door de hoofdtaak, die hem ook vrijgeeft).
const uint8_t *photoData(size_t &len);

}  // namespace webui
