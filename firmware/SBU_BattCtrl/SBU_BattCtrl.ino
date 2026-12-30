/*
  BattCtrl  -  Batteriesteuerung fuer SMA Sunny Backup (SBU 5000) mit Lithium-Batterie
  ====================================================================================
  Version 2.1.0, Stand 2026-12-30
  SPDX-License-Identifier: MIT
  Sketch: SBU_BattCtrl.ino (frueher HoLaCaMFTP), Board: Arduino UNO R4 Minima

  Konfiguration: config.h (Anlage), secrets.h (Zugangsdaten, Vorlage secrets.example.h)

  Der Arduino ersetzt die SMA "Meter Box fuer Sunny Backup" (SBU-Meterbox), die im
  Original den Stromzaehler ausliest und an den SBU meldet: Er liest den Netzsaldo vom
  Sunny Home Manager (Speedwire-Multicast), berechnet daraus eine "virtuelle
  Zaehlerleistung" Psbu und sendet sie per CAN (0x410) an den SBU, der sie
  auf null regelt.  Ueber Psbu wird dem SBU damit die Regelstrategie
  vorgegeben.

  Vorzeichen
    grid.powerW   + = Einspeisung, - = Bezug          (MQTT GridPower = -powerW)
    batt.powerW   + = Laden,       - = Entladen       (MQTT Power     = -powerW)
    Psbu / Pdiff  + = "SBU sieht Einspeisung" -> SBU laedt mehr
                  - = "SBU sieht Bezug"       -> SBU entlaedt mehr / laedt weniger

  Betriebsarten (target_mode / target_power)
    0  Eigenverbrauch (Netz auf die Nullpunkt-Regellage regeln, "Margin": + = leichter Bezug)
         target_power = 0 : normale Nulleinspeisung wie mit der Original-Meter-Box
         target_power > 0 : mindestens mit dieser Leistung laden (ggf. aus dem
                            Netz); PV-Ueberschuss darueber wird ZUSAETZLICH geladen
         target_power < 0 : Entladen auf hoechstens diese Leistung begrenzen (wie in BatCtrl.txt beschrieben)
    1  SoC halten: kein Entladen, Laden nur aus PV-Ueberschuss
    2  Ueberschuss ins Netz, Batterie ruht
         target_power > 0 : Einspeisebegrenzung - was darueber liegt, wird geladen
    Ab SoC <= min_soc wird nicht mehr entladen (min_soc = 0 schaltet das ab), ebenfalls mit Hysterese.
    Ab SoC >= max_soc wird in allen Modi nicht mehr geladen, bis der SoC um der SoC-Hysterese
    gefallen ist.  Modus 0 mit target_power > 0 haelt die Batterie dann auf 0 W (kein Entladen),
    Modus 0 mit target_power = 0 darf weiter ins Haus entladen.

  SoC-Adaption (Balancing): Start per MQTT (.../soc_adaptation = start) oder Weboberflaeche.  Laedt mit
    fester Leistung bis SoC = 100 %, Ende auch durch Abbruch oder maximale Laufzeit.  Meldet per MQTT
    den Zustand und die Tage seit dem letzten Abschluss.

  Sollwertquellen, waehlbar auf der Weboberflaeche
    Auto  : MQTT (Home Assistant) > Zeitplan-Datei (FTP) > Handwerte
    Datei : Zeitplan-Datei > Handwerte        (MQTT-Sollwerte werden ignoriert)
    Hand  : nur Handwerte
  Die Handwerte (Vorgabe: Modus 1, 0 W) sind zugleich der Rueckfall, wenn nichts anderes gilt.

  Weboberflaeche: Seite aus BattCtrlPage.h, Daten per /api/state, Aenderungen per /api/set.
  Regelparameter, Handwerte und Betriebsart lassen sich dort aendern und im EEPROM speichern.

  Ablauf
    loop() ist nicht blockierend aufgebaut.  Ein Regelschritt (Berechnung + CAN)
    laeuft bei jedem neuen Home-Manager-Datagramm, ersatzweise nach
    CTRL_FALLBACK_MS.  Der SBU wertet fortlaufend den zuletzt gesendeten Wert aus
    (nicht je Botschaft), die Senderate ist fuer die Regelung daher unkritisch.  MQTT-Ausgabe, Webserver, FTP und NTP sind davon entkoppelt.
*/

#include <SPI.h>
#include <Ethernet.h>
#include <EthernetUdp.h>
#include <time.h>
#include <TimeLib.h>
#include <CAN.h>
#include <ArduinoMqttClient.h>
#include <EEPROM.h>
#if defined(ARDUINO_ARCH_RENESAS_UNO)
#include <WDT.h>              // Hardware-Watchdog des RA4M1 (Renesas-Core, UNO R4)
#define BC_HAS_WDT 1
#else
#define BC_HAS_WDT 0          // anderer Core / PC-Test: ohne Hardware-Watchdog
#endif

#define BATTCTRL_VERSION "2.1.0"
#define BATTCTRL_DATE    "2026-12-30"

#include "config.h"           // Anlagenkonfiguration
#include "secrets.h"          // mac, ip, multicastIP/Port, serialSMA, MQTT_*, FTP_* (Vorlage: secrets.example.h)
#include "BattCtrlPage.h"     // Weboberflaeche (HTML/CSS/JS)

/* ====================================================================== */
/*  Konfiguration                                                          */
/* ====================================================================== */

// --- Pins (Praefix BC_, weil z. B. PIN_LED im UNO-R4-Core schon belegt ist) ---
// Belegung siehe config.h
const uint8_t BC_PIN_SD_CS    = CFG_PIN_SD_CS;
const uint8_t BC_PIN_LED      = CFG_PIN_LED;
const uint8_t BC_PIN_RELAY1   = CFG_PIN_RELAY1;    // Balancer-Relais 1
const uint8_t BC_PIN_RELAY2   = CFG_PIN_RELAY2;    // Balancer-Relais 2
const uint8_t BC_PIN_GRID_ON  = CFG_PIN_GRID_ON;   // Rueckmeldung Netzrelais
const uint8_t BC_PIN_CAN_CS   = CFG_PIN_CAN_CS;
const uint8_t BC_PIN_ETH_CS   = CFG_PIN_ETH_CS;

// --- Regler ---
// Die einstellbaren Regelparameter stehen weiter unten in der Tabelle params[].
const double TARGET_POWER_MAX = CFG_TARGET_POWER_MAX_W;
const double PSBU_MAX_W       = 30000.0;
const bool   USE_SHELLY_DEFAULT = CFG_USE_SHELLY_DEFAULT;        // Shelly EM als Ersatz, solange kein frischer CAN-Wert vorliegt (per MQTT/Web umschaltbar)

// --- Regelparameter: zur Laufzeit auf der Weboberflaeche einstellbar, im EEPROM speicherbar ---
struct Param {
  const char* key;       // Kurzname fuer /api/set
  const char* name;
  const char* unit;
  double def, minV, maxV, step;
  uint8_t dec;
  double val;
};
enum ParamId : uint8_t { P_GAIN_FEED, P_GAIN_DRAW, P_GAIN_HOLD, P_DEADBAND, P_SETTLE, P_SPIKE_TIME, P_SOC_HYST, P_MARGIN, P_CAN_WINDOW, P_SHELLY_WINDOW,
                         P_SAT_PSBU, P_SAT_DELTA, P_SAT_DETECT, P_SAT_RELEASE, P_BATT_PREF, P_MIN_SOC,
                         P_ADAPT_POWER, P_ADAPT_HOURS, P_PLAUS_W, P_PROBE_INT, P_PROBE_DUR, P_PROBE_OFF,
                         P_SAT_MINHOLD, P_SAT_REL_BAND, P_SAT_DOWN_W, P_SAT_FAST_W, P_SAT_SLOW, P_SAT_INV_W, P_COUNT };
Param params[P_COUNT] = {
  //  key   Name                                     Einheit  Standard  min    max   Schritt Nachk.
  { "gf", "Verst\u00e4rkung Netz bei Einspeisung",     "",      1.00,   0.10,  2.00,  0.05,  2, 1.00 },
  { "gd", "Verst\u00e4rkung Netz bei Bezug",           "",      1.00,   0.10,  2.00,  0.05,  2, 1.00 },
  { "gh", "Verst\u00e4rkung Batterie halten (0 W)",    "",      0.70,   0.10,  2.00,  0.05,  2, 0.70 },
  { "db", "Totband beim Halten",                      "W",    45.0,    0.0, 200.0,   5.0,  0, 45.0 },
  { "st", "Einregelzeit vor dem Totband",             "s",    10.0,    0.0, 120.0,   1.0,  0, 10.0 },
  { "sp", "Ausrei\u00dfer ignorieren bis",               "s",     2.0,    0.0,  10.0,   0.2,  1, 2.0 },
  { "hy", "SoC-Hysterese an Max/Min SoC",               "%",     2.0,    0.0,  10.0,   1.0,  0, 2.0 },
  { "mg", "Netz-Nullpunkt-Regellage ohne MQTT (+ = Bezug)", "W", 40.0, -200.0, 500.0, 5.0, 0, 40.0 },
  { "cw", "Wirkfenster CAN-Messwert",                 "s",     3.1,    0.5, 120.0,   0.5,  1, 3.1 },
  { "sw", "Wirkfenster Shelly-Messwert",              "s",     5.0,    0.5, 120.0,   0.5,  1, 5.0 },
  // Saettigungserkennung: Regler fordert anhaltend mehr, die Batterie folgt aber nicht
  { "xp", "S\u00e4ttigung: Schwelle Psbu",                "W",   100.0,   20.0, 1000.0, 10.0,  0, 100.0 },
  { "xd", "S\u00e4ttigung: Batterie folgt ab",            "W",   100.0,   20.0, 1000.0, 10.0,  0, 100.0 },
  { "xt", "S\u00e4ttigung: Erkennungszeit an Grenze",     "s",     6.0,    1.0,   60.0,  0.5,  1, 6.0 },
  { "xr", "S\u00e4ttigung: R\u00fccknahmezeit",              "s",     30.0,    0.5,  120.0,  0.5,  1, 30.0 },
  // Beide CAN-Quellen messen die Batterie getrennt und weichen voneinander ab; es wird fest eine bevorzugt.
  { "bq", "Batterieleistung aus: 0 = SBU (0x305), 1 = BMS (0x356)", "", 0.0, 0.0, 1.0, 1.0, 0, 0.0 },
  { "ms", "Min SoC ohne MQTT (0 = aus)",              "%",    CFG_MIN_SOC_DEFAULT, 0.0, 90.0, 1.0, 0, CFG_MIN_SOC_DEFAULT },
  // SoC-Adaption (Balancing): laedt durchgehend, bis der SoC auf 100 % springt
  { "ap", "SoC-Adaption: Ladeleistung",               "W",  CFG_ADAPT_POWER_W, 500.0, 5000.0, 100.0, 0, CFG_ADAPT_POWER_W },
  { "ah", "SoC-Adaption: max. Laufzeit",              "h",     5.0,    0.5,   24.0,   0.5,  1, 5.0 },
  // Gegenpruefung der beiden CAN-Messungen: weicht die bevorzugte um mehr als diesen Wert von der
  // anderen ab, gilt die, die naeher am bisherigen Wert liegt (faengt kurze Fehlwerte des BMS ab)
  { "pw", "Gegenpr\u00fcfung SBU/BMS: max. Abweichung (0 = aus)", "W", 1500.0, 0.0, 5000.0, 100.0, 0, 1500.0 },
  // Pruefphase waehrend "charge": SaturationSurplus wird kurz um den Abschlag gesenkt, damit die
  // Verbraucher zuruecknehmen und die Batterie zeigen kann, ob ihre Grenze echt ist
  { "pi", "S\u00e4ttigung: Pr\u00fcfung alle (0 = aus)",      "s",   180.0,    0.0,  1800.0, 30.0,  0, 180.0 },
  { "pd", "S\u00e4ttigung: Pr\u00fcfdauer",                   "s",    20.0,    5.0,   120.0,  5.0,  0, 20.0 },
  { "po", "S\u00e4ttigung: Pr\u00fcfabschlag auf Surplus",    "W",   500.0,  100.0,  2000.0, 50.0,  0, 500.0 },
  // Austritts-Hysterese: Uebernehmen Zusatzverbraucher nach dem Eintritt zu viel, faellt die Batterie unter
  // ihr Niveau.  Das ist keine neue Grenze - die Meldung bleibt, und SaturationSurplus fordert Ruecknahme.
  { "xm", "S\u00e4ttigung: Mindesthaltezeit",              "s",    60.0,    0.0,   600.0, 10.0,  0, 60.0 },
  { "xb", "S\u00e4ttigung: R\u00fccknahme ab (unter Grenze)", "W",   500.0,  100.0,  3000.0, 50.0,  0, 500.0 },
  // Absenken des Niveaus nur bei deutlicher, anhaltender Forderung (Psbu ueber diesem Wert, Ruecknahmezeit lang).
  // Kleine Restforderungen entstehen, wenn Zusatzverbraucher uebernehmen und der SBU traege nachregelt.
  { "xs", "S\u00e4ttigung: Grenze senken ab Psbu",          "W",   300.0,  100.0,  3000.0, 50.0,  0, 300.0 },
  // Schnellausstieg: Bei Lade-Saettigung 3 s lang Netzbezug ueber diesem Wert (bei Entlade-Saettigung: Einspeisung)
  // -> sofort Ende, auch in der Mindesthaltezeit.  Dann fehlt eindeutig Leistung statt Platz in der Batterie.
  { "xg", "S\u00e4ttigung: Sofort-Ende ab Netz gegen",      "W",  1500.0,  300.0, 10000.0, 100.0, 0, 1500.0 },
  // Schnelle Erkennung (xt) nur nahe einer bekannten Grenze: Wechselrichter (xw) oder BMS-Grenze aus 0x351 (CCL/DCL x U).
  // Sonst muss die Batterie laenger (xu) stehen - so taeuscht die langsame Rampe des SBU keine Saettigung vor.
  { "xu", "S\u00e4ttigung: Erkennungszeit sonst",          "s",    20.0,    5.0,  120.0,  1.0,  0, 20.0 },
  { "xw", "S\u00e4ttigung: Wechselrichter-Grenze",         "W",  CFG_INVERTER_LIMIT_W, 1000.0, 10000.0, 100.0, 0, CFG_INVERTER_LIMIT_W },
};
#define PV(id) (params[id].val)
const bool   CAN_RX_BMS_ALARMS = CFG_CAN_RX_BMS_ALARMS;         // auch 0x35A (Alarme/Warnungen des BMS) empfangen; oeffnet den CAN-Filter weiter

// Zeitliche Verstaerkungsstaffel der batteriegefuehrten Regelung (bewaehrt aus der ersten Version):
// 8-s-Zyklus, in den ersten 4,1 s volle, danach reduzierte Verstaerkung.
const unsigned long BATT_GAIN_CYCLE_MS = 8000UL;
const unsigned long BATT_GAIN_HIGH_MS  = 4100UL;
const double BATT_GAIN_HIGH         = 1.0;
const double BATT_GAIN_HIGH_CHARGE  = 1.0 / 1.2;
const double BATT_GAIN_LOW          = 1.0 / 1.6;

// --- Zeiten ---
const unsigned long HEARTBEAT_MS          = 10000UL;  // jeder MQTT-Wert spaetestens so oft, auch ohne Aenderung (HA expire_after)
const unsigned long WATCHDOG_INTERVAL_MS  = 60000UL;  // Watchdog-Bit toggelt alle 60 s
const unsigned long CTRL_MIN_INTERVAL_MS  = 150UL;    // SMA: Werte nicht schneller als alle 200 ms senden; etwas Luft fuer
                                                      // schwankende Ankunftszeiten bei 200 ms Messintervall des Home Managers
const unsigned long CTRL_FALLBACK_MS      = 1500UL;   // Regelschritt ohne neues SHM-Datagramm (> SHM-Sendeintervall!)
const unsigned long SHM_TIMEOUT_MS        = 15000UL;  // Home Manager gilt als ausgefallen
// Die Botschaft 0x305 kommt unregelmaessig.  Der SBU integriert den zuletzt gesendeten Wert
// fortlaufend, deshalb wirkt ein Batteriemesswert nur ein Zeitfenster lang auf Psbu (Parameter
// "Wirkfenster"); danach wird 0 gesendet (SBU haelt seine Leistung), bis ein neuer Messwert da ist.
const unsigned long CAN_MSG_TIMEOUT_MS    = 10000UL;  // Anzeige "Timeout" je CAN-Botschaft
const unsigned long MQTT_CMD_TIMEOUT_MS   = 30000UL;  // target_mode / target_power muessen so oft kommen
const unsigned long MQTT_RECONNECT_MS     = 15000UL;
const unsigned long SCHEDULE_LOAD_MS      = 1800000UL; // Zeitplan alle 30 min per FTP laden
const unsigned long SCHEDULE_EVAL_MS      = 10000UL;
const unsigned long FTP_READ_TIMEOUT_MS   = 5000UL;  // Download der Datei insgesamt
const unsigned long FTP_REPLY_TIMEOUT_MS  = 2000UL;  // je Antwort des FTP-Servers
#ifndef FTP_PORT
#define FTP_PORT 21
#endif
const unsigned long HTTP_TIMEOUT_MS       = 300UL;
const unsigned long SERIAL_WAIT_MS        = 4000UL;   // beim Start so lange auf den Serial Monitor warten (USB)
const unsigned long STATUS_PRINT_MS       = 10000UL;  // Statuszeile auf Serial, 0 = aus
const uint16_t      NET_CONNECT_TIMEOUT_MS = 1000;    // TCP-Verbindungsaufbau (MQTT/FTP)

// --- Zeitplan-Datei ---
const char SCHEDULE_FILE_DEFAULT[] = CFG_SCHEDULE_FILE;   // Pfad auf dem FTP-Server, auf der Weboberflaeche aenderbar
const int  SCHED_MAX_ROWS  = 100;

// --- NTP ---
IPAddress timeServer(CFG_NTP_SERVER);
const int timeZone = CFG_TIME_ZONE;          // siehe config.h
const unsigned int NTP_LOCAL_PORT = 8888;
const int NTP_PACKET_SIZE = 48;

// --- MQTT-Topics (Eingang) ---
const char TOPIC_MODE[]      = "HomeBattery/MqttRemoteControl/target_mode";
const char TOPIC_MAX_SOC[]   = "HomeBattery/MqttRemoteControl/max_soc";
const char TOPIC_MIN_SOC[]   = "HomeBattery/MqttRemoteControl/min_soc";     // unter diesem SoC wird nicht entladen
const char TOPIC_POWER[]     = "HomeBattery/MqttRemoteControl/target_power";
const char TOPIC_SURPLUS[]   = "HomeBattery/MqttRemoteControl/pv_surplus";
const char TOPIC_BALANCER[]  = "HomeBattery/MqttRemoteControl/balancer_on";
const char TOPIC_MARGIN[]    = "HomeBattery/MqttRemoteControl/grid_power_margin";
const char TOPIC_SOC_ADAPT[] = "HomeBattery/MqttRemoteControl/soc_adaptation";  // "start" startet, "stop" bricht ab
const char TOPIC_DEBUG[]     = "HomeBattery/MqttRemoteControl/debug";       // optional: "true"/"false"
const char TOPIC_USE_SHELLY[] = "HomeBattery/MqttRemoteControl/use_shelly"; // optional: "true"/"false"
const char TOPIC_SHELLY[]    = CFG_TOPIC_SHELLY;

/* ====================================================================== */
/*  Typen                                                                  */
/* ====================================================================== */

// 0x305/0x306 sendet der Sunny Backup selbst (eigene Messwerte, laut SMA-Doku sekuendlich),
// 0x356 kommt von einem externen BMS, falls vorhanden.
struct Msg305 { uint16_t batV; int16_t batA; int16_t batT; int16_t batSOC; unsigned long rxMs; bool seen; bool ok; float intervalMs; };
struct Msg306 { uint16_t batSOH; uint8_t batCp; uint8_t batOs; uint16_t batEm; uint16_t batBcVs; unsigned long rxMs; bool seen; bool ok; };
struct Msg356 { int16_t batV; int16_t batA; int16_t batT; unsigned long rxMs; bool seen; bool ok; float intervalMs; };

// 0x35A vom BMS: je 16 Alarme und Warnungen, gemeldet als Bitpaar "kommt"/"geht"
// 0x351 vom BMS: Lade-/Entladegrenzen, nach denen der SBU laedt (CVL, CCL, DCL, DVL)
struct Msg351 { uint16_t cvl; int16_t ccl; int16_t dcl; uint16_t dvl; unsigned long rxMs; bool seen; bool ok; };
struct Msg35A { uint16_t alarms; uint16_t warnings; unsigned long rxMs; bool seen; };

struct GridData {
  double drawW;          // Bezug [W]
  double feedW;          // Einspeisung [W]
  double powerW;         // feedW - drawW  (+ = Einspeisung)
  uint32_t drawKWh;      // Zaehlerstand Bezug
  uint32_t feedKWh;      // Zaehlerstand Einspeisung
  unsigned long rxMs;
  bool seen;
  bool valid;            // frische SHM-Daten vorhanden
  bool gridOn;           // Netzrelais-Rueckmeldung
};

enum BattSource : uint8_t { SRC_BATT_NONE, SRC_BATT_SHELLY, SRC_BATT_305, SRC_BATT_356 };

// Zaehler fuer verworfene Batteriewerte (Gegenpruefung)
uint32_t battRejects = 0;
unsigned long battRejectLastMs = 0;
unsigned long battRejectRxMs = 0;      // Empfangszeit der zuletzt verworfenen Botschaft (je Botschaft nur einmal zaehlen)

struct BattData {
  double powerW;         // + = Laden
  double powerInW;
  double powerOutW;
  double energyInKWh;
  double energyOutKWh;
  int soc;               // ganzzahlig [%]
  bool valid;            // CAN-Daten frisch genug fuer die Regelung
  uint8_t source;
  unsigned long lastIntegrateMs;
};

struct MqttCmd {
  int mode;
  int maxSoc;
  int minSoc;
  double targetW;
  double pvSurplusW;
  double marginW;
  bool balancerOn;
  double shellyW;                       // Batterieleistung laut Shelly EM, + = Laden
  unsigned long modeRxMs, powerRxMs, shellyRxMs;
  bool modeSeen, powerSeen, shellySeen;
};

enum SetpointSource : uint8_t { SP_INIT, SP_HAND, SP_FILE, SP_MQTT, SP_ADAPT };   // tatsaechlich wirksame Quelle

// Zeitpunkt der letzten erfolgreich abgeschlossenen SoC-Adaption, eigener EEPROM-Bereich (stromausfallsicher)
struct AdaptRecord { uint32_t magic; uint32_t lastDone; uint16_t sum; };
const uint32_t ADAPT_MAGIC = 0xADA70001UL;
const int EEPROM_ADDR_ADAPT = 512;

// Hardware-Watchdog und Neustart-Diagnose
const unsigned long WDT_TIMEOUT_MS = 5000UL;   // RA4M1: hoechstens 5592 ms
struct ResetStats { uint32_t magic; uint32_t boots; uint32_t wdtResets; };
const uint32_t RESET_MAGIC = 0xB0075001UL;
const int EEPROM_ADDR_RESET = 640;
// Wo die Hauptschleife gerade ist.  Liegt im nicht initialisierten RAM und uebersteht so einen
// Watchdog-Reset: Nach dem Neustart steht dort, wo es gehangen hat.
enum LoopStep : uint8_t { STEP_SETUP, STEP_CAN, STEP_MQTT, STEP_HTTP, STEP_FTP, STEP_SHM, STEP_CTRL, STEP_PUBLISH, STEP_NTP, STEP_COUNT };
const char* const STEP_TXT[STEP_COUNT] = { "setup", "can", "mqtt", "http", "ftp", "shm", "control", "publish", "ntp" };
enum ResetReason : uint8_t { RR_UNKNOWN, RR_POWER, RR_WDT, RR_SOFT, RR_BROWNOUT, RR_PIN, RR_LOWMEM };
const char* const RR_TXT[] = { "unknown", "power-on", "watchdog", "software", "brown-out", "reset-pin", "lowmem" };
const long LOWMEM_RESTART_B = 4000;            // Sicherheitsnetz: darunter gezielter Neustart
enum SourceSelect   : uint8_t { SEL_AUTO, SEL_FILE, SEL_HAND };         // Betriebsart laut Weboberflaeche

struct HandValues { int mode; int targetW; int maxSoc; bool balancerOn; };

// Im EEPROM abgelegte Einstellungen
struct Persist {
  uint32_t magic;
  uint8_t count;                       // Anzahl gespeicherter Parameter
  char key[16][3];                     // Parameter werden ueber ihren Kurznamen zugeordnet,
  float val[16];                       // neue oder umsortierte Parameter setzen nichts zurueck
  uint8_t sel;
  int8_t handMode;
  int16_t handTargetW;
  uint8_t handMaxSoc;
  uint8_t handBalancer;
  uint8_t useShelly;
  char filePath[48];
  uint16_t sum;
};
const uint32_t PERSIST_MAGIC = 0xBC040000UL;

// Fortsetzung fuer Parameter ab Nummer 17 (der erste Block hat nur 16 Plaetze; so bleiben
// bestehende Einstellungen beim Hinzufuegen neuer Parameter erhalten)
struct PersistExt {
  uint32_t magic;
  uint8_t count;
  char key[16][3];
  float val[16];
  uint16_t sum;
};
const uint32_t PERSIST_EXT_MAGIC = 0xBC050000UL;
const int EEPROM_ADDR_PERSIST_EXT = 256;

struct Setpoints {
  int mode;
  int maxSoc;
  int minSoc;
  double targetW;
  double marginW;
  bool balancerOn;
  uint8_t source;
};

struct ScheduleRow { time_t t; int8_t mode; int16_t powerW; };

// Ein Messpunkt je Regelschritt fuer den Verlauf der Weboberflaeche.  Der Arduino haelt nur die
// letzten SAMPLE_RING Punkte vor; die Seite holt sie laufend ab und fuehrt die Historie selbst.
struct Sample { uint32_t ms; int16_t gridW; int16_t battW; int16_t psbu; uint8_t src; };
const uint16_t SAMPLE_RING = 80;       // bei 200-ms-Takt 16 s Vorrat

enum CtrlState : uint8_t {
  ST_ISLAND, ST_SELF, ST_SELF_FULL, ST_CHARGE_TARGET, ST_DISCHARGE_TARGET,
  ST_PV_ONLY, ST_HOLD, ST_FEED_LIMIT, ST_NO_GRID_DATA, ST_NO_BATT_DATA, ST_SELF_EMPTY
};

struct CtrlIn {
  int mode;
  double targetW;
  bool full;             // Max SoC erreicht (mit Hysterese): nicht laden
  bool empty;            // Min SoC erreicht (mit Hysterese): nicht entladen
  double gridW;          // + = Einspeisung
  double battW;          // + = Laden
  double marginW;
  bool pvSurplus;
  bool gridOn, gridValid, battValid;
  unsigned long nowMs;
};

struct CtrlOut {
  double psbu;           // an den SBU gesendete Zaehlerleistung
  double pdiff;          // wirksame Regelabweichung vor Verstaerkung
  uint8_t state;
};

struct PubItem {
  const char* topic;
  uint8_t decimals;
  bool asBool;               // "true"/"false" statt Zahl
  bool debugFast;            // im Debug-Modus bei jedem Regelschritt senden
  double deadband;           // 0 = jede Aenderung
  unsigned long heartbeatMs; // spaetestens so oft senden
  unsigned long minGapMs;    // Mindestabstand fuer aenderungsbedingtes Senden
  double last;
  unsigned long lastMs;
  bool sent;
};

enum PubId : uint8_t {
  PUB_GRID_ON, PUB_GRID_POWER,
  PUB_VOLTAGE, PUB_AMPERE, PUB_POWER, PUB_POWER_IN, PUB_POWER_OUT,
  PUB_ENERGY_IN, PUB_ENERGY_OUT, PUB_TEMPERATURE, PUB_SOC,
  PUB_WATCHDOG, PUB_PSBU, PUB_PDIFF,
  PUB_AGE_305, PUB_AGE_356, PUB_AGE_SHELLY, PUB_AGE_MQTT_POWER, PUB_AGE_MQTT_MODE, PUB_AGE_SHM,
  PUB_CTRL_MODE, PUB_CTRL_TARGET, PUB_CTRL_SOURCE, PUB_CTRL_STATE, PUB_CTRL_MAX_SOC, PUB_CTRL_MIN_SOC, PUB_BATT_REJECTS,
  PUB_COUNT
};

// Gepufferte Ausgabe fuer die Webseite (ein TCP-Paket je 256 Byte statt je println).
// Der Puffer liegt bewusst nicht auf dem Stack (UNO R4: nur 1 KB Stack).
static uint8_t pageStorage[512];
class PageBuf : public Print {
  public:
    explicit PageBuf(EthernetClient& c) : _c(c), _n(0) {}
    using Print::write;
    virtual size_t write(uint8_t b) {
      pageStorage[_n++] = b;
      if (_n >= sizeof(pageStorage)) send();
      return 1;
    }
    void send() {
      if (_n) _c.write(pageStorage, _n);
      _n = 0;
    }
  private:
    EthernetClient& _c;
    size_t _n;
};

/* ====================================================================== */
/*  Globale Objekte und Zustand                                            */
/* ====================================================================== */

EthernetUDP    udpShm;                 // Speedwire-Multicast vom Home Manager
EthernetUDP    udpNtp;
EthernetClient ftpCmd, ftpData;
EthernetServer server(80);
EthernetClient mqttNet;
MqttClient     mqttClient(mqttNet);

Msg305 msg305;
Msg306 msg306;
Msg356 msg356;
Msg35A msg35A;
Msg351 msg351;
GridData grid;
BattData batt;
MqttCmd  cmd;
Setpoints sp;
CtrlOut  ctrl;

ScheduleRow schedule[SCHED_MAX_ROWS];
int  scheduleRows   = 0;
bool scheduleActive = false;
int  scheduleMode   = 0;
int  schedulePowerW = 0;
int  scheduleErrorLine = 0;            // > 0: Fehler in dieser Zeile der Datei
bool scheduleReload = false;           // Datei im naechsten Durchlauf neu laden
char scheduleFile[48] = "";

bool watchdogBit = false;
HandValues hand  = { 1, 0, CFG_MAX_SOC_DEFAULT, true };   // Vorgabe: SoC halten
uint8_t srcSelect = SEL_AUTO;
bool settingsDirty = false;    // ungespeicherte Aenderungen
bool ledOn       = false;
bool useShelly   = USE_SHELLY_DEFAULT;
bool debugMode   = false;      // haeufigeres Senden der Regelgroessen
bool socFull     = false;      // max_soc erreicht, Laden gesperrt (mit Hysterese)
bool socEmpty    = false;      // min_soc erreicht, Entladen gesperrt (mit Hysterese)
bool initDone    = false;      // Wartephase auf erste MQTT-Sollwerte beendet

unsigned long bootMs = 0, lastWatchdogMs = 0, lastCtrlMs = 0;
__attribute__((section(".noinit"))) volatile uint32_t hangMagic;
__attribute__((section(".noinit"))) volatile uint8_t  hangStep;
const uint32_t HANG_MAGIC = 0x48414E47UL;
const uint32_t LOWMEM_MAGIC = 0x4C4F574DUL;
__attribute__((section(".noinit"))) volatile uint32_t lowmemMagic;   // gesetzt vor dem gezielten Neustart
uint8_t resetReason = RR_UNKNOWN;
int8_t  lastHangStep = -1;                 // Schritt beim letzten Watchdog-Reset (-1 = keiner / unbekannt)
char    resetFlagsTxt[20] = "-";
ResetStats resetStats = { 0, 0, 0 };
unsigned long diagPubMs = 0;
inline void setStep(uint8_t st) { hangStep = st; hangMagic = HANG_MAGIC; }
long freeRamBytes();
double battVoltageV();
double chargePowerLimitW();
double knownLimitW(int8_t dir);
inline void wdtRefresh() {
#if BC_HAS_WDT
  WDT.refresh();
#endif
}
unsigned long lastMqttAttemptMs = 0, lastScheduleLoadMs = 0, lastScheduleEvalMs = 0;
unsigned long holdSettleStartMs = 0;   // Beginn der Einregelzeit beim Halten
uint8_t holdPrevState = 0xFF;
Sample samples[SAMPLE_RING];
uint32_t sampleSeq = 0;                // Anzahl bisher aufgezeichneter Messpunkte

// Saettigungserkennung
// charge/discharge = Batterie haengt an einer Leistungsgrenze; full/empty = an der SoC-Grenze gesperrt
enum SatState : uint8_t { SAT_NONE, SAT_CHARGE, SAT_DISCHARGE, SAT_FULL, SAT_EMPTY };
const char* const SAT_TXT[] = { "none", "charge", "discharge", "full", "empty" };
uint8_t satState = SAT_NONE;           // erkannte Leistungsgrenze (nur none/charge/discharge)
uint8_t satOut = SAT_NONE;             // gemeldeter Zustand einschliesslich full/empty
int8_t  satDir = 0;                    // Richtung der anstehenden Forderung: +1 laden, -1 entladen, 0 keine
unsigned long satWindowStartMs = 0;    // seit wann die Batterie der Forderung nicht folgt
unsigned long satLastDemandMs = 0;     // letzte Forderung ueber der Schwelle
double satPeakW = 0;                   // bisher hoechste Batterieleistung in Forderungsrichtung
double satWinSumW = 0;                 // Summe und Anzahl der Werte im Erkennungsfenster (fuer den Mittelwert)
unsigned long satWinCount = 0;
double satAvgW = 0;                    // geglaettete Batterieleistung (fuer die Meldung)
unsigned long satLastMs = 0;
double satSlowW = 0;                   // stark geglaettete Batterieleistung (Zeitkonstante 20 s)
double satPlateauW = 0;
double satTopW = 0;                    // hoechstes Niveau dieser Saettigung (Bezug fuer den Austritt durch Anstieg)                // Niveau (in Saettigungsrichtung), auf dem die Batterie haengt
unsigned long satOnPlateauMs = 0;      // zuletzt auf diesem Niveau gesehen
double satPowerW = 0, satUnmetW = 0;   // gemeldete Werte
double satSurplusW = 0;                // Leistung am Netzpunkt, die ein Zusatzverbraucher noch aufnehmen (+) bzw. abgeben (-) soll
uint8_t satPubState = 0xFF;
unsigned long satEnterMs = 0;          // Eintritt in die aktuelle Saettigung (Mindesthaltezeit)
unsigned long satRiseMs = 0;
unsigned long satStrongMs = 0;
unsigned long satAgainstMs = 0;        // seit wann das Netz deutlich gegen die Saettigung laeuft (0 = nicht)         // seit wann deutlich mehr gefordert wird (0 = nicht)           // seit wann die Batterie deutlich ueber dem Niveau liegt (0 = nicht)
bool satProbe = false;                 // Pruefphase laeuft
unsigned long satProbeRefMs = 0;       // Beginn der laufenden Pruefung bzw. Bezug fuer die naechste
bool satPubProbe = false;
double satPubPowerW = 0, satPubUnmetW = 0, satPubSurplusW = 0, satPubLimitW = 0;
double satLimitW = 0;                  // erkannte Leistungsgrenze (nur bei charge/discharge)

// SoC-Adaption
bool adaptActive = false;
unsigned long adaptStartMs = 0, adaptFullSinceMs = 0;
bool adaptFullSeen = false;
bool socBelowFullSeen = false;         // SoC lag seit dem Start schon einmal unter 100 % (fuer den "natuerlichen" Abschluss)
bool socFullCounted = false;           // dieser 100-%-Durchgang wurde schon gezaehlt
uint32_t adaptLastDone = 0;            // Zeitstempel (Arduino-Uhr) des letzten Abschlusses, 0 = unbekannt
bool adaptStampPending = false;        // Abschluss ohne gueltige Uhrzeit: Zeitstempel nachtragen, sobald die Uhr geht
const char* adaptLastEnd = "";         // Ausgang des letzten Laufs seit dem Start des Arduino
uint8_t adaptPubActive = 0xFF;
long adaptPubDays = -1;
unsigned long adaptPubMs = 0;
unsigned long satPubMs = 0;

bool holdOutside = false;              // Batterieleistung liegt gerade ausserhalb des Totbands ...
unsigned long holdOutsideSinceMs = 0;  // ... und zwar seit diesem Zeitpunkt

// Laufzeitmessung fuer die Weboberflaeche
double shmIntervalMs = 0;              // geglaetteter Abstand der Home-Manager-Datagramme = Regeltakt
unsigned long lastFreshMs = 0, lastLoopStartMs = 0, loopWindowStartMs = 0;
unsigned long loopMaxCurMs = 0, loopMaxMs = 0;   // laengster Schleifendurchlauf im laufenden / letzten 10-s-Fenster
unsigned long battGainCycleMs = 0, lastStatusPrintMs = 0, lastStatusPubMs = 0;
uint32_t lastStatusSig = 0xFFFFFFFFUL;

uint8_t shmBuffer[1024];
byte    ntpBuffer[NTP_PACKET_SIZE];

const char* const CTRL_STATE_TXT[] = {
  "Inselbetrieb (Netz aus)", "Eigenverbrauch", "Eigenverbrauch, SoC-Grenze erreicht",
  "Laden mit Mindestleistung", "Eigenverbrauch, Entladen begrenzt", "Laden nur aus PV-\u00dcberschuss",
  "Batterie halten", "Einspeisebegrenzung", "Keine Netzdaten - Batterie auf 0 W",
  "Keine Batteriedaten", "Eigenverbrauch, Min SoC erreicht (kein Entladen)"
};
// Reihenfolge wie in der SMA-Doku (Alarm/Warnung 1..16)
const char* const BMS_MSG_TXT[16] = {
  "General", "HighVoltage", "LowVoltage", "HighTemp", "LowTemp", "HighTempCharge", "LowTempCharge", "HighCurrent",
  "HighCurrentCharge", "Contactor", "ShortCircuit", "BmsInternal", "CellImbalance", "Reserved14", "Reserved15", "Generator"
};
const char* const BATT_SRC_TXT[] = { "none", "Shelly EM", "CAN msg 305", "CAN msg 356" };
const char* const SP_SRC_TXT[]   = { "Start (warte auf MQTT)", "Hand", "Zeitplan-Datei", "MQTT", "SoC-Adaption" };

//                    topic                              dec bool  dbg   deadb  heartbeat minGap
PubItem pub[PUB_COUNT] = {
  { "HomeBattery/GridOn",                     0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/GridPower",                  2, false, true,  10.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/Voltage",                    1, false, false,  0.2,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/Ampere",                     1, false, false,  1.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/Power",                      2, false, true,  10.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/PowerIn",                    2, false, false, 10.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/PowerOut",                   2, false, false, 10.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/EnergyIn",                   3, false, false, 0.01,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/EnergyOut",                  3, false, false, 0.01,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/Temperature",                1, false, false,  0.5,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/SoC",                        1, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/Watchdog",          0, true,  false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/Psbu",              2, false, true,  50.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/Pdiff",             2, false, true,  50.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/AgeMsg305",         2, false, false, 60.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/AgeMsg356",         2, false, false, 60.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/AgeShellyEM",       2, false, false, 60.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/AgeMqttPower",      2, false, false, 60.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/AgeMqttMode",       2, false, false, 60.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  { "HomeBattery/DiagVals/AgeSHMmsg",         2, false, false, 60.0,  HEARTBEAT_MS, 1000UL, 0, 0, false },
  // Zustand des Reglers (rein informativ)
  { "HomeBattery/DiagVals/CtrlMode",          0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/CtrlTargetPower",   0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/CtrlSource",        0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/CtrlState",         0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/CtrlMaxSoc",        0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/CtrlMinSoc",        0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
  { "HomeBattery/DiagVals/BattRejects",       0, false, false,  0.0,  HEARTBEAT_MS,    0UL, 0, 0, false },
};

/* ====================================================================== */
/*  Hilfsfunktionen                                                        */
/* ====================================================================== */

// ueberlaufsicher (millis() laeuft nach 49 Tagen ueber)
static inline bool elapsed(unsigned long nowMs, unsigned long sinceMs, unsigned long intervalMs) {
  return (nowMs - sinceMs) >= intervalMs;
}

static inline double ageSeconds(unsigned long nowMs, unsigned long sinceMs) {
  return (double)(nowMs - sinceMs) / 1000.0;
}

static inline uint16_t be16(const uint8_t* p) { return ((uint16_t)p[0] << 8) | p[1]; }
static inline uint32_t be32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint64_t be64(const uint8_t* p) { return ((uint64_t)be32(p) << 32) | be32(p + 4); }
static inline uint16_t le16(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline void putLe32(uint8_t* p, uint32_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}

static bool textIsTrue(const char* s) {
  return !strcasecmp(s, "true") || !strcasecmp(s, "on") || !strcmp(s, "1");
}

/* ====================================================================== */
/*  CAN: Empfang 0x305/0x306 (SBU), 0x356 (BMS); Senden 0x410..0x412       */
/* ====================================================================== */

// 4 Bytes = 16 Bitpaare: "kommt" setzt, "geht" loescht; 00 und 11 lassen den Zustand unveraendert
uint16_t bmsUpdateBits(uint16_t active, const uint8_t* d) {
  for (uint8_t i = 0; i < 16; i++) {
    uint8_t pair = (d[i / 4] >> ((i % 4) * 2)) & 0x03;
    if (pair == 0x01) active |= (uint16_t)(1u << i);
    else if (pair == 0x02) active &= (uint16_t)~(1u << i);
  }
  return active;
}

// aktive Alarme/Warnungen als Text "A, B, C" in buf; liefert die Anzahl
uint8_t bmsListText(uint16_t bits, char* buf, size_t size, const char* sep) {
  uint8_t count = 0;
  size_t n = 0;
  buf[0] = 0;
  for (uint8_t i = 0; i < 16; i++) {
    if (!(bits & (1u << i))) continue;
    count++;
    size_t need = strlen(BMS_MSG_TXT[i]) + strlen(sep);
    if (n + need + 1 >= size) continue;                  // passt nicht mehr: nur noch zaehlen
    if (n) { strcpy(buf + n, sep); n += strlen(sep); }
    strcpy(buf + n, BMS_MSG_TXT[i]);
    n += strlen(BMS_MSG_TXT[i]);
  }
  return count;
}

// Betriebszustand des SBU aus 0x306 (laut SMA-Doku: 0 ---, 1 Operating, 3 Warning, 4 Failure)
const char* sbuStateText(uint8_t os) {
  switch (os) {
    case 0: return "---";
    case 1: return "Operating";
    case 3: return "Warning";
    case 4: return "Failure";
    default: return "unknown";
  }
}

bool statusProblem() {
  return (msg306.seen && msg306.batOs == 4) || msg35A.alarms != 0;
}

// gleitender Mittelwert des Empfangsabstands einer Botschaft (Luecken ueber 30 s zaehlen nicht mit)
float rxInterval(float avg, bool seenBefore, unsigned long dtMs) {
  if (!seenBefore || dtMs > 30000UL) return avg;
  return avg <= 0 ? (float)dtMs : avg + 0.1f * ((float)dtMs - avg);
}

void canReceive(unsigned long nowMs) {
  // alle anstehenden Botschaften abholen
  for (uint8_t n = 0; n < 8; n++) {
    int size = CAN.parsePacket();
    if (size <= 0) break;
    long id = CAN.packetId();
    uint8_t d[8];
    uint8_t len = 0;
    while (CAN.available()) {
      int b = CAN.read();
      if (len < 8) d[len++] = (uint8_t)b;
    }
    if (len != 8) continue;

    if (id == 0x305) {
      msg305.batV   = le16(d);                 // 0,1 V
      msg305.batA   = (int16_t)le16(d + 2);    // 0,1 A, negativ = Laden
      msg305.batT   = (int16_t)le16(d + 4);    // 0,1 degC
      msg305.batSOC = (int16_t)le16(d + 6);    // 0,1 %
      msg305.intervalMs = rxInterval(msg305.intervalMs, msg305.seen, nowMs - msg305.rxMs);
      msg305.rxMs = nowMs; msg305.seen = true; msg305.ok = true;
    } else if (id == 0x306) {
      msg306.batSOH  = le16(d);
      msg306.batCp   = d[2];
      msg306.batOs   = d[3];
      msg306.batEm   = le16(d + 4);
      msg306.batBcVs = le16(d + 6);
      msg306.rxMs = nowMs; msg306.seen = true; msg306.ok = true;
    } else if (id == 0x356) {
      msg356.batV = (int16_t)le16(d);          // 0,01 V
      msg356.batA = (int16_t)le16(d + 2);      // 0,1 A, positiv = Laden
      msg356.batT = (int16_t)le16(d + 4);
      msg356.intervalMs = rxInterval(msg356.intervalMs, msg356.seen, nowMs - msg356.rxMs);
      msg356.rxMs = nowMs; msg356.seen = true; msg356.ok = true;
    } else if (id == 0x351) {
      msg351.cvl = le16(d);                    // Ladeschlussspannung 0,1 V
      msg351.ccl = (int16_t)le16(d + 2);       // Ladestromgrenze 0,1 A
      msg351.dcl = (int16_t)le16(d + 4);       // Entladestromgrenze 0,1 A
      msg351.dvl = le16(d + 6);                // Entladeschlussspannung 0,1 V
      msg351.rxMs = nowMs; msg351.seen = true; msg351.ok = true;
    } else if (id == 0x35A) {
      msg35A.alarms   = bmsUpdateBits(msg35A.alarms, d);
      msg35A.warnings = bmsUpdateBits(msg35A.warnings, d + 4);
      msg35A.rxMs = nowMs; msg35A.seen = true;
    }
  }

  // Timeout-Anzeige je Botschaft
  if (msg305.ok && elapsed(nowMs, msg305.rxMs, CAN_MSG_TIMEOUT_MS)) { msg305.ok = false; Serial.println(F("Timeout CAN 0x305")); }
  if (msg306.ok && elapsed(nowMs, msg306.rxMs, CAN_MSG_TIMEOUT_MS)) { msg306.ok = false; Serial.println(F("Timeout CAN 0x306")); }
  if (msg356.ok && elapsed(nowMs, msg356.rxMs, CAN_MSG_TIMEOUT_MS)) { msg356.ok = false; Serial.println(F("Timeout CAN 0x356")); }
  if (msg351.ok && elapsed(nowMs, msg351.rxMs, CAN_MSG_TIMEOUT_MS)) { msg351.ok = false; Serial.println(F("Timeout CAN 0x351")); }
}

void canSendFrame(long id, const uint8_t* data) {
  CAN.beginPacket(id, 8);
  CAN.write(data, 8);
  CAN.endPacket();
}

// 0x410 Zaehlerleistung, 0x411 PV-Energie (0), 0x412 Netz-Energiezaehler
void canSendMeter(double psbu) {
  uint8_t d[8];
  double mag = fabs(psbu);
  if (mag > PSBU_MAX_W) mag = PSBU_MAX_W;
  uint16_t raw = (uint16_t)mag;

  d[0] = 0; d[1] = 0; d[2] = 1;
  d[3] = lowByte(raw);
  d[4] = highByte(raw);
  d[5] = (psbu < 0) ? 32 : 36;       // 32 = Bezug (-), 36 = Einspeisung (+)
  d[6] = 0; d[7] = 0;
  canSendFrame(0x410, d);

  memset(d, 0, sizeof(d));
  canSendFrame(0x411, d);

  putLe32(d, grid.feedKWh);
  putLe32(d + 4, grid.drawKWh);
  canSendFrame(0x412, d);
}

/* ====================================================================== */
/*  Sunny Home Manager (Speedwire Energy-Meter-Protokoll)                  */
/* ====================================================================== */

// true, wenn ein gueltiges Datagramm unseres Home Managers mit Bezug UND Einspeisung gelesen wurde
bool parseShmDatagram(const uint8_t* buf, int len, unsigned long nowMs) {
  if (len < 28 || buf[0] != 'S' || buf[1] != 'M' || buf[2] != 'A') return false;

  const uint8_t* p   = buf + 4;
  const uint8_t* end = buf + len;
  bool gotDraw = false, gotFeed = false;
  double drawW = 0, feedW = 0;
  uint32_t drawKWh = grid.drawKWh, feedKWh = grid.feedKWh;

  while (p + 4 <= end) {
    uint16_t groupLen = be16(p);
    uint16_t groupTag = be16(p + 2);
    p += 4;
    if (groupTag == 0 && groupLen == 0) break;       // Endemarke
    if (p + groupLen > end) return false;            // defekt / anderes Protokoll

    if (groupTag == 0x0010) {                        // Datengruppe
      const uint8_t* g    = p;
      const uint8_t* gEnd = p + groupLen;
      if (groupLen < 12) return false;
      if (be16(g) != 0x6069) return false;           // nur Energy-Meter-Protokoll
      if (be32(g + 4) != (uint32_t)serialSMA) return false;   // fremdes Geraet
      g += 12;                                       // Protokoll, SusyID, Seriennr., Zeitstempel

      while (g + 4 <= gEnd) {                        // OBIS-Datensaetze
        uint8_t channel = g[0], index = g[1], type = g[2];
        g += 4;
        if (type == 8) {                             // Zaehler [Ws]
          if (g + 8 > gEnd) break;
          uint64_t v = be64(g);
          g += 8;
          if (index == 1) drawKWh = (uint32_t)(v / 3600000ULL);
          else if (index == 2) feedKWh = (uint32_t)(v / 3600000ULL);
        } else if (type == 4) {                      // Momentanwert [0,1 W]
          if (g + 4 > gEnd) break;
          uint32_t v = be32(g);
          g += 4;
          if (index == 1) { drawW = v * 0.1; gotDraw = true; }
          else if (index == 2) { feedW = v * 0.1; gotFeed = true; }
        } else if (channel == 144) {                 // Software-Version
          g += 4;
        } else {
          break;                                     // unbekannter Datensatz
        }
      }
    }
    p += groupLen;
  }

  if (!(gotDraw && gotFeed)) return false;
  grid.drawW = drawW;
  grid.feedW = feedW;
  grid.powerW = feedW - drawW;
  grid.drawKWh = drawKWh;
  grid.feedKWh = feedKWh;
  grid.rxMs = nowMs;
  grid.seen = true;
  return true;
}

// liest alle anstehenden Datagramme; true, wenn neue Netzdaten vorliegen
bool shmReceive(unsigned long nowMs) {
  bool fresh = false;
  for (uint8_t n = 0; n < 4; n++) {
    int size = udpShm.parsePacket();
    if (size <= 0) break;
    if (udpShm.remotePort() == 9522) continue;            // eigene Pakete des Home Managers an Port 9522: nicht ausgewertet
    if (size > (int)sizeof(shmBuffer)) continue;          // zu gross - verwerfen
    int got = udpShm.read(shmBuffer, sizeof(shmBuffer));
    if (got > 0 && parseShmDatagram(shmBuffer, got, nowMs)) fresh = true;
  }
  return fresh;
}

void gridUpdateValidity(unsigned long nowMs) {
  grid.gridOn = digitalRead(BC_PIN_GRID_ON);
  grid.valid = grid.gridOn && grid.seen && !elapsed(nowMs, grid.rxMs, SHM_TIMEOUT_MS);
  if (!grid.valid) {                 // Werte nullen, wenn Home Manager / Netz weg
    grid.drawW = 0;
    grid.feedW = 0;
    grid.powerW = 0;
  }
}

/* ====================================================================== */
/*  SoC-Adaption (Balancing)                                               */
/*  Einmal gestartet, laedt die Batterie durchgehend mit der eingestellten */
/*  Leistung (auch aus dem Netz), bis der SoC auf 100 % springt.  Ende     */
/*  auch durch Abbruch oder nach der maximalen Laufzeit.  Der Zeitpunkt    */
/*  des letzten Abschlusses wird im EEPROM festgehalten.                   */
/* ====================================================================== */

bool timeValid() {
  return timeStatus() != timeNotSet && now() > (time_t)1735689600UL;   // gestellt und nach dem 01.01.2025
}

static uint16_t adaptSum(uint32_t t) {
  return (uint16_t)(t ^ (t >> 16) ^ 0xA5A5u);
}

void adaptSave() {
  AdaptRecord r;
  r.magic = ADAPT_MAGIC;
  r.lastDone = adaptLastDone;
  r.sum = adaptSum(adaptLastDone);
  EEPROM.put(EEPROM_ADDR_ADAPT, r);
}

void adaptLoad() {
  AdaptRecord r;
  EEPROM.get(EEPROM_ADDR_ADAPT, r);
  adaptLastDone = (r.magic == ADAPT_MAGIC && r.sum == adaptSum(r.lastDone)) ? r.lastDone : 0;
}

// Tage seit dem letzten Abschluss.  Neutral 0, wenn die Uhr nicht geht, nichts gespeichert ist
// oder der gespeicherte Zeitpunkt in der Zukunft liegt.
long adaptAgeDays() {
  if (!timeValid() || adaptLastDone == 0) return 0;
  uint32_t t = (uint32_t)now();
  return t < adaptLastDone ? 0 : (long)((t - adaptLastDone) / 86400UL);
}

bool adaptStart() {
  if (adaptActive) return true;
  if (msg305.seen && msg305.batSOC >= 1000) {       // steht schon auf 100 %: nichts zu tun
    adaptLastEnd = "nicht gestartet, SoC bereits 100 %";
    return false;
  }
  adaptActive = true;
  adaptStartMs = millis();
  adaptLastEnd = "";
  Serial.println(F("SoC-Adaption gestartet"));
  return true;
}

void adaptStop(const char* reason) {
  if (!adaptActive) return;
  adaptActive = false;
  adaptLastEnd = reason;
  Serial.print(F("SoC-Adaption beendet: ")); Serial.println(reason);
}

// Abschluss festhalten (oder nachtragen, sobald die Uhr geht)
void adaptRecordDone() {
  if (timeValid()) { adaptLastDone = (uint32_t)now(); adaptSave(); adaptStampPending = false; }
  else adaptStampPending = true;
}

void adaptService(unsigned long nowMs) {
  if (adaptStampPending && timeValid()) {            // Zeitstempel nachtragen
    adaptStampPending = false;
    adaptLastDone = (uint32_t)now();
    adaptSave();
  }

  // Der SoC springt auf 100 %: frischer Wert steht 3 s lang auf 100 %.  Das zaehlt als Adaption,
  // egal ob das Programm laeuft oder die Batterie "natuerlich" voll wird.  Gezaehlt wird nur ein
  // Durchgang von unter 100 % auf 100 % - steht der SoC schon beim Start des Arduino auf 100 %, nicht.
  bool full100 = false;
  if (msg305.ok) {
    if (msg305.batSOC < 1000) {
      socBelowFullSeen = true;
      socFullCounted = false;
      adaptFullSeen = false;
    } else {
      if (!adaptFullSeen) { adaptFullSeen = true; adaptFullSinceMs = nowMs; }
      full100 = elapsed(nowMs, adaptFullSinceMs, 3000UL);
    }
  }
  if (full100 && socBelowFullSeen && !socFullCounted) {
    socFullCounted = true;
    if (adaptActive) adaptStop("abgeschlossen (SoC 100 %)");
    else { adaptLastEnd = "SoC ohne Programm auf 100 % gelaufen"; Serial.println(F("SoC auf 100 %: als Adaption gezaehlt")); }
    adaptRecordDone();
    return;
  }

  if (adaptActive && elapsed(nowMs, adaptStartMs, (unsigned long)(PV(P_ADAPT_HOURS) * 3600000.0)))
    adaptStop("abgebrochen (maximale Laufzeit)");
}

// Zustand sofort bei Wechsel, sonst alle 10 s (HEARTBEAT_MS):
//   HomeBattery/Status/SocAdaptation         idle / active
//   HomeBattery/Status/SocAdaptationAgeDays  Tage seit dem letzten Abschluss (0 = unbekannt oder heute)
void publishAdaptation(unsigned long nowMs) {
  if (!mqttClient.connected()) return;
  const long days = adaptAgeDays();
  if ((uint8_t)adaptActive == adaptPubActive && days == adaptPubDays && !elapsed(nowMs, adaptPubMs, HEARTBEAT_MS)) return;
  mqttClient.beginMessage("HomeBattery/Status/SocAdaptation");
  mqttClient.print(adaptActive ? "active" : "idle");
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/Status/SocAdaptationAgeDays");
  mqttClient.print((double)days, 0);
  mqttClient.endMessage();
  adaptPubActive = adaptActive;
  adaptPubDays = days;
  adaptPubMs = nowMs;
}

/* ====================================================================== */
/*  MQTT: Verbindung und Empfang                                           */
/* ====================================================================== */

void onMqttMessage(int messageSize) {
  (void)messageSize;
  String topic = mqttClient.messageTopic();
  // Das Retain-Kennzeichen liefert die Bibliothek nur, solange der Inhalt noch nicht gelesen ist
  // (danach -1) - deshalb hier vor dem Lesen abfragen.
  const bool retained = mqttClient.messageRetain() == 1;
  char msg[24];
  uint8_t n = 0;
  while (mqttClient.available()) {
    char c = (char)mqttClient.read();
    if (n < sizeof(msg) - 1) msg[n++] = c;
  }
  msg[n] = 0;
  unsigned long nowMs = millis();

  if (topic == TOPIC_POWER) {
    cmd.targetW = constrain(atof(msg), -TARGET_POWER_MAX, TARGET_POWER_MAX);
    cmd.powerRxMs = nowMs; cmd.powerSeen = true;
  } else if (topic == TOPIC_MODE) {
    int m = atoi(msg);
    if (m >= 0 && m <= 2) { cmd.mode = m; cmd.modeRxMs = nowMs; cmd.modeSeen = true; }
  } else if (topic == TOPIC_MAX_SOC) {
    cmd.maxSoc = constrain(atoi(msg), 0, 100);
  } else if (topic == TOPIC_MIN_SOC) {
    cmd.minSoc = constrain(atoi(msg), 0, 90);
  } else if (topic == TOPIC_SURPLUS) {
    cmd.pvSurplusW = atof(msg);
  } else if (topic == TOPIC_BALANCER) {
    cmd.balancerOn = textIsTrue(msg);
  } else if (topic == TOPIC_MARGIN) {
    cmd.marginW = atof(msg);
  } else if (topic == TOPIC_SOC_ADAPT) {
    // Eine gespeicherte ("retained") Nachricht kaeme nach jedem Neustart erneut an und wuerde die
    // Adaption jedes Mal starten - deshalb zaehlen nur frisch gesendete Befehle.
    if (retained) return;
    if (textIsTrue(msg) || !strcasecmp(msg, "start")) adaptStart();
    else if (!strcasecmp(msg, "stop") || !strcasecmp(msg, "false") || !strcasecmp(msg, "off") || !strcmp(msg, "0"))
      adaptStop("abgebrochen (MQTT)");
  } else if (topic == TOPIC_DEBUG) {
    debugMode = textIsTrue(msg);
  } else if (topic == TOPIC_USE_SHELLY) {
    useShelly = textIsTrue(msg);
  } else if (topic == TOPIC_SHELLY) {
    cmd.shellyW = -atof(msg);                       // Shelly: + = Entladen
    cmd.shellyRxMs = nowMs; cmd.shellySeen = true;
  }
}

bool mqttConnect() {
  wdtRefresh();                                      // Verbindungsaufbau dauert hoechstens ca. 4 s (1 s TCP + 3 s MQTT)
  Serial.print(F("MQTT: verbinde mit ")); Serial.println(MQTT_HOST);
  if (!mqttClient.connect(MQTT_HOST, MQTT_PORT)) {
    Serial.print(F("MQTT: Fehler ")); Serial.println(mqttClient.connectError());
    return false;
  }
  mqttClient.subscribe(TOPIC_MODE);
  mqttClient.subscribe(TOPIC_MAX_SOC);
  mqttClient.subscribe(TOPIC_MIN_SOC);
  mqttClient.subscribe(TOPIC_POWER);
  mqttClient.subscribe(TOPIC_SURPLUS);
  mqttClient.subscribe(TOPIC_BALANCER);
  mqttClient.subscribe(TOPIC_MARGIN);
  mqttClient.subscribe(TOPIC_DEBUG);
  mqttClient.subscribe(TOPIC_SOC_ADAPT);
  mqttClient.subscribe(TOPIC_USE_SHELLY);
  mqttClient.subscribe(TOPIC_SHELLY);
  Serial.println(F("MQTT: verbunden"));
  diagPubMs = millis() - HEARTBEAT_MS;              // Diagnose (Neustartgrund) gleich senden
  return true;
}

// haelt die Verbindung (auch nach Broker-/HA-Neustart) und verarbeitet Eingaenge
void mqttService(unsigned long nowMs) {
  if (mqttClient.connected()) {
    mqttClient.poll();
  } else if (elapsed(nowMs, lastMqttAttemptMs, MQTT_RECONNECT_MS)) {
    lastMqttAttemptMs = nowMs;
    mqttConnect();
  }
}

/* ====================================================================== */
/*  Zeitplan-Datei per FTP                                                 */
/*  Zeile:  TT.MM.JJJJ hh:mm:ss <Modus> <Leistung>      '#' = Kommentar    */
/* ====================================================================== */

time_t tmConvert_t(int YYYY, byte MM, byte DD, byte hh, byte mm, byte ss) {
  tmElements_t tmSet;
  tmSet.Year = YYYY - 1970;
  tmSet.Month = MM;
  tmSet.Day = DD;
  tmSet.Hour = hh;
  tmSet.Minute = mm;
  tmSet.Second = ss;
  return makeTime(tmSet);
}

// 1 = Zeile uebernommen, 0 = Kommentar/Leerzeile, -1 = Fehler
int parseScheduleLine(const char* s, int rowIndex) {
  while (*s == ' ' || *s == '\t' || *s == '\r') s++;
  if (*s == 0 || *s == '#') return 0;

  long v[8];
  for (uint8_t k = 0; k < 8; k++) {
    while (*s == ' ' || *s == '\t' || *s == '.' || *s == ':' || *s == '\r') s++;
    char* endPtr;
    v[k] = strtol(s, &endPtr, 10);
    if (endPtr == s) return -1;                    // zu wenige Werte
    s = endPtr;
  }
  while (*s == ' ' || *s == '\t' || *s == '\r') s++;
  if (*s != 0) return -1;                          // zu viele Werte

  if (v[0] < 1 || v[0] > 31 || v[1] < 1 || v[1] > 12 || v[2] < 2000 || v[2] > 2099 ||
      v[3] < 0 || v[3] > 23 || v[4] < 0 || v[4] > 59 || v[5] < 0 || v[5] > 59 ||
      v[6] < 0 || v[6] > 2 || v[7] < -TARGET_POWER_MAX || v[7] > TARGET_POWER_MAX) return -1;
  if (rowIndex >= SCHED_MAX_ROWS) return -1;

  time_t t = tmConvert_t((int)v[2], (byte)v[1], (byte)v[0], (byte)v[3], (byte)v[4], (byte)v[5]);
  if (rowIndex > 0 && t <= schedule[rowIndex - 1].t) return -1;   // Zeiten muessen aufsteigend sein

  schedule[rowIndex].t = t;
  schedule[rowIndex].mode = (int8_t)v[6];
  schedule[rowIndex].powerW = (int16_t)v[7];
  return 1;
}

// Fehler in der Datei fuehren nicht mehr zum Stillstand, sondern zu "kein Zeitplan"
// --- kleiner FTP-Client ohne dynamischen Speicher -----------------------
// Ersetzt die Bibliothek ArduinoFTPClient: Die belegte bei jedem Abruf (alle 30 min) dauerhaft Heap
// (ca. 80 B je Abruf, FreeRam-Verlauf 12./13.12.2026).  Hier nur feste Puffer, Ablauf:
// USER, PASS, TYPE I, PASV, RETR, Datenverbindung lesen, QUIT.

// Eine Antwortzeile lesen (ohne CR/LF).  false bei Zeitueberschreitung oder Verbindungsende.
bool ftpReadLine(EthernetClient& c, char* buf, size_t size) {
  size_t n = 0;
  const unsigned long t0 = millis();
  while (!elapsed(millis(), t0, FTP_REPLY_TIMEOUT_MS)) {
    if (c.available() > 0) {
      int ch = c.read();
      if (ch < 0) continue;
      if (ch == '\n') { buf[n] = 0; return true; }
      if (ch != '\r' && n < size - 1) buf[n++] = (char)ch;
    } else if (!c.connected()) {
      break;
    } else {
      wdtRefresh();
    }
  }
  buf[n] = 0;
  return false;
}

// Antwort lesen (auch mehrzeilig "123-..." bis "123 ...").  Gibt den Code zurueck, 0 bei Fehler.
int ftpReply(EthernetClient& c, char* buf, size_t size) {
  if (!ftpReadLine(c, buf, size)) return 0;
  const int code = atoi(buf);
  if (strlen(buf) >= 4 && buf[3] == '-') {
    char first[4] = { buf[0], buf[1], buf[2], 0 };
    for (int i = 0; i < 50; i++) {
      if (!ftpReadLine(c, buf, size)) return 0;
      if (strncmp(buf, first, 3) == 0 && buf[3] == ' ') break;
    }
  }
  return code;
}

// Befehl senden und Antwortcode liefern
int ftpCommand(EthernetClient& c, const char* cmd, const char* arg, char* buf, size_t size) {
  c.print(cmd);
  if (arg) { c.print(' '); c.print(arg); }
  c.print("\r\n");
  return ftpReply(c, buf, size);
}

void scheduleLoad() {
  Serial.println(F("FTP: lade Zeitplan"));
  static char rep[96];
  static uint8_t chunk[256];
  static char line[80];
  size_t n = 0;
  int rows = 0, lineNo = 0, errorLine = 0;
  bool tooLong = false, transferred = false;
  const char* fail = nullptr;
  rep[0] = 0;

  wdtRefresh();
  if (!ftpCmd.connect(IPAddress(FTP_CLIENT), FTP_PORT)) fail = "keine Verbindung";
  else if (ftpReply(ftpCmd, rep, sizeof(rep)) != 220) fail = "keine Begruessung";
  else {
    int r = ftpCommand(ftpCmd, "USER", FTP_USER, rep, sizeof(rep));
    if (r == 331) r = ftpCommand(ftpCmd, "PASS", FTP_PASS, rep, sizeof(rep));
    if (r != 230) fail = "Anmeldung abgelehnt";
    else if (ftpCommand(ftpCmd, "TYPE", "I", rep, sizeof(rep)) != 200) fail = "TYPE abgelehnt";
    else if (ftpCommand(ftpCmd, "PASV", nullptr, rep, sizeof(rep)) != 227) fail = "PASV abgelehnt";
    else {
      // "227 Entering Passive Mode (h1,h2,h3,h4,p1,p2)"
      int h[6] = { 0 };
      const char* q = strchr(rep, '(');
      if (!q || sscanf(q + 1, "%d,%d,%d,%d,%d,%d", &h[0], &h[1], &h[2], &h[3], &h[4], &h[5]) != 6) fail = "PASV unlesbar";
      else if (!ftpData.connect(IPAddress(h[0], h[1], h[2], h[3]), (uint16_t)(h[4] * 256 + h[5]))) fail = "keine Datenverbindung";
      else {
        r = ftpCommand(ftpCmd, "RETR", scheduleFile, rep, sizeof(rep));
        if (r != 150 && r != 125) fail = "Datei nicht gefunden";
        else {
          transferred = true;
          const unsigned long t0 = millis();
          while (!errorLine && !elapsed(millis(), t0, FTP_READ_TIMEOUT_MS)) {
            wdtRefresh();
            int avail = ftpData.available();
            if (avail <= 0) {
              if (!ftpData.connected()) break;     // Server hat die Datei fertig gesendet
              continue;
            }
            int len = ftpData.read(chunk, avail < (int)sizeof(chunk) ? avail : (int)sizeof(chunk));
            if (len <= 0) continue;
            for (int i = 0; i < len && !errorLine; i++) {
              char c = (char)chunk[i];
              if (c != '\n') {
                if (n < sizeof(line) - 1) line[n++] = c; else tooLong = true;
                continue;
              }
              line[n] = 0;
              lineNo++;
              int pr = parseScheduleLine(line, rows);
              if (tooLong && pr != 0) pr = -1;         // ueberlange Kommentarzeilen sind erlaubt
              if (pr < 0) errorLine = lineNo; else rows += pr;
              n = 0;
              tooLong = false;
            }
          }
          if (!errorLine && n > 0) {                   // letzte Zeile ohne Zeilenende
            line[n] = 0;
            lineNo++;
            int pr = parseScheduleLine(line, rows);
            if (tooLong && pr != 0) pr = -1;
            if (pr < 0) errorLine = lineNo; else rows += pr;
          }
          ftpData.stop();
          ftpReply(ftpCmd, rep, sizeof(rep));          // "226 Transfer complete" (Ergebnis egal)
        }
        ftpData.stop();
      }
    }
    char bye[40];
    ftpCommand(ftpCmd, "QUIT", nullptr, bye, sizeof(bye));
  }
  ftpCmd.stop();
  wdtRefresh();

  if (fail) {
    // Netz- oder Serverproblem: bisherigen Zeitplan behalten
    Serial.print(F("FTP: Fehler - ")); Serial.print(fail);
    Serial.print(F(" (")); Serial.print(rep); Serial.println(F(")"));
    if (!transferred) return;
  }
  if (errorLine) {
    Serial.print(F("FTP: Fehler im Zeitplan, Zeile ")); Serial.println(errorLine);
    rows = 0;
  }
  scheduleErrorLine = errorLine;
  scheduleRows = rows;
  Serial.print(F("FTP: Zeilen im Zeitplan: ")); Serial.println(scheduleRows);
}

// aktiver Eintrag = letzter Eintrag, dessen Zeitpunkt erreicht ist; der letzte gilt unbegrenzt weiter
void scheduleEvaluate() {
  bool active = false;
  int mode = 0, powerW = 0;
  if (scheduleRows > 0 && timeStatus() != timeNotSet) {
    time_t t = now();
    for (int i = 0; i < scheduleRows && schedule[i].t <= t; i++) {
      active = true;
      mode = schedule[i].mode;
      powerW = schedule[i].powerW;
    }
  }
  if (active != scheduleActive || mode != scheduleMode || powerW != schedulePowerW) {
    Serial.print(F("Zeitplan: aktiv=")); Serial.print(active);
    Serial.print(F(" Modus=")); Serial.print(mode);
    Serial.print(F(" Leistung=")); Serial.println(powerW);
  }
  scheduleActive = active;
  scheduleMode = mode;
  schedulePowerW = powerW;
}

void scheduleService(unsigned long nowMs) {
  if (scheduleReload || elapsed(nowMs, lastScheduleLoadMs, SCHEDULE_LOAD_MS)) {
    scheduleReload = false;
    lastScheduleLoadMs = nowMs;
    scheduleLoad();
    lastScheduleEvalMs = nowMs - SCHEDULE_EVAL_MS;     // gleich neu auswerten
  }
  if (elapsed(nowMs, lastScheduleEvalMs, SCHEDULE_EVAL_MS)) {
    lastScheduleEvalMs = nowMs;
    scheduleEvaluate();
  }
}

/* ====================================================================== */
/*  Sollwertquelle waehlen                                                 */
/*  (eine laufende SoC-Adaption uebersteuert alles)                        */
/*  Auto: MQTT > Datei > Hand    Datei: Datei > Hand    Hand: nur Hand     */
/* ====================================================================== */

void selectSetpointsNormal(unsigned long nowMs);

void selectSetpoints(unsigned long nowMs) {
  selectSetpointsNormal(nowMs);
  if (!adaptActive) return;
  // SoC-Adaption uebersteuert jede Quelle: laden mit fester Leistung, ohne SoC-Grenzen, Balancer an
  sp.source = SP_ADAPT;
  sp.mode = 0;
  sp.targetW = PV(P_ADAPT_POWER);
  sp.maxSoc = 101;                                   // nie "voll": Ende ist allein SoC = 100 %
  sp.minSoc = 0;
  sp.balancerOn = true;
}

void selectSetpointsNormal(unsigned long nowMs) {
  bool mqttValid = cmd.powerSeen && cmd.modeSeen &&
                   !elapsed(nowMs, cmd.powerRxMs, MQTT_CMD_TIMEOUT_MS) &&
                   !elapsed(nowMs, cmd.modeRxMs, MQTT_CMD_TIMEOUT_MS);

  if (srcSelect == SEL_AUTO) {
    if (mqttValid) {
      initDone = true;
      sp.source = SP_MQTT;
      sp.mode = cmd.mode;
      sp.targetW = cmd.targetW;
      sp.maxSoc = cmd.maxSoc;
      sp.minSoc = cmd.minSoc;
      sp.marginW = cmd.marginW;
      sp.balancerOn = cmd.balancerOn;
      return;
    }
    if (!initDone) {                                 // nach dem Start bis zu 30 s auf MQTT warten
      if (!elapsed(nowMs, bootMs, MQTT_CMD_TIMEOUT_MS)) { sp.source = SP_INIT; return; }
      initDone = true;
    }
  } else {
    initDone = true;
  }

  sp.marginW = PV(P_MARGIN);
  sp.minSoc = (int)PV(P_MIN_SOC);
  if (srcSelect != SEL_HAND && scheduleActive) {
    sp.source = SP_FILE;
    sp.mode = scheduleMode;
    sp.targetW = schedulePowerW;
    sp.maxSoc = 100;
    sp.balancerOn = true;
  } else {
    sp.source = SP_HAND;
    sp.mode = hand.mode;
    sp.targetW = hand.targetW;
    sp.maxSoc = hand.maxSoc;
    sp.balancerOn = hand.balancerOn;
  }
}

/* ====================================================================== */
/*  Batterieleistung, Energiezaehler                                       */
/* ====================================================================== */

void batteryUpdate(unsigned long nowMs) {
  // Energie mit der bisherigen Leistung ueber das tatsaechlich vergangene Intervall integrieren
  unsigned long dt = nowMs - batt.lastIntegrateMs;
  batt.lastIntegrateMs = nowMs;
  if (dt <= 5000UL) {                                // laengere Luecken (Blockade) nicht hochrechnen
    double kWh = fabs(batt.powerW) * (double)dt / 3.6e9;
    if (batt.powerW > 0) batt.energyInKWh += kWh;
    else if (batt.powerW < 0) batt.energyOutKWh += kWh;     // zaehlt jetzt positiv aufwaerts
  }

  // Quelle: CAN hat Vorrang (0x305 = Messung des SBU, 0x356 = Messung des BMS).  Shelly EM (AC-seitig, weicht leicht ab) nur als Ersatz, solange kein
  // frischer CAN-Wert vorliegt, und nur wenn freigegeben.  Ohne frischen Wert bleibt der letzte
  // Wert fuer Anzeige/Zaehler stehen, die Regelung nutzt ihn aber nicht (batt.valid = false).
  const unsigned long canWindowMs = (unsigned long)(PV(P_CAN_WINDOW) * 1000.0);
  bool fresh305 = msg305.seen && !elapsed(nowMs, msg305.rxMs, canWindowMs);
  bool fresh356 = msg356.seen && !elapsed(nowMs, msg356.rxMs, canWindowMs);
  bool freshSh  = useShelly && cmd.shellySeen && !elapsed(nowMs, cmd.shellyRxMs, (unsigned long)(PV(P_SHELLY_WINDOW) * 1000.0));
  const double p305 = (double)((long)msg305.batV * -(long)msg305.batA / 100);   // 0,1 V * 0,1 A, + = Laden
  const double p356 = (double)((long)msg356.batV * (long)msg356.batA / 1000);   // 0,01 V * 0,1 A, + = Laden

  // Gegenpruefung: Sind beide frisch und weichen um mehr als den Grenzwert voneinander ab, ist eine
  // davon ein Fehlwert (z. B. die kurzen 125-A-Spitzen des BMS).  Dann gilt die Messung, die naeher
  // am bisherigen Wert liegt.  Bei einem echten schnellen Lastwechsel kostet das hoechstens einen
  // Messwert Verzoegerung, weil dann beide Messungen kurz darauf wieder zusammenpassen.
  if (fresh305 && fresh356 && PV(P_PLAUS_W) > 0 && fabs(p305 - p356) > PV(P_PLAUS_W)) {
    const bool prefBms = PV(P_BATT_PREF) >= 0.5;
    const double pref  = prefBms ? p356 : p305;
    const double other = prefBms ? p305 : p356;
    if (fabs(other - batt.powerW) < fabs(pref - batt.powerW)) {
      batt.powerW = other;
      batt.source = prefBms ? SRC_BATT_305 : SRC_BATT_356;
      const unsigned long rx = prefBms ? msg356.rxMs : msg305.rxMs;
      if (rx != battRejectRxMs) {                       // je verworfener Botschaft nur einmal zaehlen
        battRejectRxMs = rx;
        battRejects++;
        battRejectLastMs = nowMs;
        Serial.print(F("Batteriewert verworfen: ")); Serial.print(pref, 0);
        Serial.print(F(" W statt ")); Serial.print(other, 0); Serial.println(F(" W"));
      }
      batt.valid = true;
      batt.powerInW  = batt.powerW > 0 ?  batt.powerW : 0;
      batt.powerOutW = batt.powerW < 0 ? -batt.powerW : 0;
      if (msg305.seen) batt.soc = (int)(msg305.batSOC * 0.1);
      return;
    }
  }

  // Sind beide CAN-Quellen frisch, gilt fest die bevorzugte.  (Frueher gewann die juengere Botschaft;
  // weil SBU und BMS leicht unterschiedlich messen, sprang der Wert dadurch im Sekundentakt.)
  if (fresh305 && fresh356) {
    if (PV(P_BATT_PREF) >= 0.5) fresh305 = false; else fresh356 = false;
  }

  if (fresh305) {
    batt.powerW = p305;
    batt.source = SRC_BATT_305;
  } else if (fresh356) {
    batt.powerW = p356;
    batt.source = SRC_BATT_356;
  } else if (freshSh) {
    batt.powerW = cmd.shellyW;
    batt.source = SRC_BATT_SHELLY;
  }
  batt.valid = fresh305 || fresh356 || freshSh;
  batt.powerInW  = batt.powerW > 0 ?  batt.powerW : 0;
  batt.powerOutW = batt.powerW < 0 ? -batt.powerW : 0;

  if (msg305.seen) batt.soc = (int)(msg305.batSOC * 0.1);
}

/* ====================================================================== */
/*  Regler: berechnet die an den SBU gesendete Zaehlerleistung Psbu        */
/* ====================================================================== */
/*
  Der SBU regelt Psbu auf null (integrierendes Verhalten).  Es gibt zwei Regelabweichungen:
    Netz     eGrid = Netzleistung + Margin      (> 0: mehr laden)
    Batterie eBatt = Sollleistung - Istleistung (> 0: mehr laden)
  Wo zwei Ziele gleichzeitig gelten, wird per Max-/Min-Auswahl entschieden
  (Abloeseregelung).  Dadurch gibt es genau einen stabilen Arbeitspunkt:
    max(...)  = "mindestens so viel laden"
    min(...)  = "hoechstens so viel laden"
*/

static double gridTerm(double e) {
  return e * (e > 0 ? PV(P_GAIN_FEED) : PV(P_GAIN_DRAW));
}

static double battLoopGain(unsigned long nowMs, bool charging) {
  if (elapsed(nowMs, battGainCycleMs, BATT_GAIN_CYCLE_MS)) battGainCycleMs = nowMs;
  if ((nowMs - battGainCycleMs) < BATT_GAIN_HIGH_MS) return charging ? BATT_GAIN_HIGH_CHARGE : BATT_GAIN_HIGH;
  return BATT_GAIN_LOW;
}

void computeControlRaw(const CtrlIn& in, CtrlOut& out);

static void setOut(CtrlOut& out, uint8_t state, double pdiff, double psbu) {
  out.state = state;
  out.pdiff = pdiff;
  out.psbu = constrain(psbu, -PSBU_MAX_W, PSBU_MAX_W);
}

// waehlt aus (Regelabweichung A, Stellwert A) und (Regelabweichung B, Stellwert B) den groesseren bzw. kleineren Stellwert
static void selectTerm(CtrlOut& out, uint8_t state, bool takeMax, double eA, double uA, double eB, double uB) {
  bool a = takeMax ? (uA >= uB) : (uA <= uB);
  setOut(out, state, a ? eA : eB, a ? uA : uB);
}

void computeControl(const CtrlIn& in, CtrlOut& out) {
  computeControlRaw(in, out);
  if (out.state != holdPrevState) {                 // Uebergang: Einregelzeit neu starten
    holdPrevState = out.state;
    holdSettleStartMs = in.nowMs;
    holdOutside = false;
  }
}

void computeControlRaw(const CtrlIn& in, CtrlOut& out) {
  if (!in.gridOn) { setOut(out, ST_ISLAND, 0, 0); return; }

  const double target = in.targetW;

  const double eGrid = in.gridW + in.marginW;
  const double uGrid = gridTerm(eGrid);

  // Ohne Batteriemesswert: nur der reine Eigenverbrauch (wie mit der Original-Meter-Box) ist moeglich
  if (!in.battValid) {
    if (in.mode == 0 && in.gridValid) setOut(out, ST_SELF, eGrid, uGrid);
    else setOut(out, ST_NO_BATT_DATA, 0, 0);
    return;
  }

  const bool   full  = in.full;
  const double gain  = battLoopGain(in.nowMs, in.mode == 0 && target > 0);
  const double eZero = -in.battW;                              // Batterie auf 0 W
  const double uZero = gain * PV(P_GAIN_HOLD) * eZero;
  // Halten: Die Batterie wird erst gezielt auf 0 W geregelt.  Das Totband (Psbu = 0, SBU ruhig halten)
  // greift erst, wenn sie die Einregelzeit lang innerhalb des Totbands lag.  Die Zeit beginnt neu,
  // wenn die Leistung das Totband laenger als ein Ausreisser verlaesst oder der Reglerzustand wechselt.
  // Kurze Ausreisser (kuerzer als die eingestellte Zeit) zaehlen nicht als Verlassen.
  if (fabs(eZero) >= PV(P_DEADBAND)) {
    if (!holdOutside) { holdOutside = true; holdOutsideSinceMs = in.nowMs; }
    if (elapsed(in.nowMs, holdOutsideSinceMs, (unsigned long)(PV(P_SPIKE_TIME) * 1000.0))) holdSettleStartMs = in.nowMs;
  } else {
    holdOutside = false;
  }
  const bool settled = elapsed(in.nowMs, holdSettleStartMs, (unsigned long)(PV(P_SETTLE) * 1000.0));
  const double eHold = settled ? 0 : eZero;
  const double uHold = gain * PV(P_GAIN_HOLD) * eHold;
  // an der SoC-Grenze wird auch kleines Laden innerhalb des Totbands nicht geduldet
  const double eFull = in.battW > 0 ? eZero : eHold;
  const double uFull = gain * PV(P_GAIN_HOLD) * eFull;
  // an der Min-SoC-Grenze entsprechend: auch kleines Entladen innerhalb des Totbands wird nicht geduldet
  const double eEmpty = in.battW < 0 ? eZero : eHold;
  const double uEmpty = gain * PV(P_GAIN_HOLD) * eEmpty;

  // Ohne Netzmesswert: Laden mit Sollleistung geht weiter, sonst Batterie auf 0 W
  if (!in.gridValid) {
    if (in.mode == 0 && target > 0 && !full) setOut(out, ST_CHARGE_TARGET, target - in.battW, gain * (target - in.battW));
    else setOut(out, ST_NO_GRID_DATA, eHold, uHold);
    return;
  }

  switch (in.mode) {
    case 0: {                                                  // Eigenverbrauch
      // target ist eine Untergrenze fuer die Batterieleistung (+ = Laden):
      //   target > 0: mindestens so viel laden,  target < 0: hoechstens |target| entladen
      const double eT = target - in.battW;
      const double uT = gain * eT;
      if (full && target > 0) {
        setOut(out, ST_HOLD, eFull, uFull);                                             // Ladeauftrag erfuellt: weder laden noch entladen
      } else if (in.empty && target <= 0) {
        selectTerm(out, ST_SELF_EMPTY, true, eGrid, uGrid, eEmpty, uEmpty);             // laden ja, entladen nein
      } else if (full) {
        selectTerm(out, ST_SELF_FULL, false, eGrid, uGrid, eZero, uZero);               // entladen ja, laden nein
        if (target < 0 && uT > out.psbu) setOut(out, ST_DISCHARGE_TARGET, eT, uT);      // ... aber Entladen begrenzt
      } else if (target > 0) {
        selectTerm(out, ST_CHARGE_TARGET, true, eGrid, uGrid, eT, uT);
      } else if (target < 0) {
        selectTerm(out, ST_DISCHARGE_TARGET, true, eGrid, uGrid, eT, uT);
      } else {
        setOut(out, ST_SELF, eGrid, uGrid);
      }
      break;
    }
    case 1: {                                                  // SoC halten, nur PV-Ueberschuss laden
      if (full) { setOut(out, ST_HOLD, eFull, uFull); break; }
      const double e1 = in.gridW + (in.pvSurplus ? in.marginW : 0.0);
      // nie entladen; ohne PV-Ueberschuss bleibt Psbu innerhalb des Totbands bei 0 (SBU ruhig halten)
      selectTerm(out, ST_PV_ONLY, true, e1, gridTerm(e1), eHold, uHold);
      break;
    }
    default: {                                                 // Modus 2: Ueberschuss ins Netz
      if (full) { setOut(out, ST_HOLD, eFull, uFull); break; }
      if (target <= 0) { setOut(out, ST_HOLD, eHold, uHold); break; }
      const double eLim = in.gridW - target;                   // > 0: Einspeisung ueber Limit
      selectTerm(out, ST_FEED_LIMIT, true, eLim, gridTerm(eLim), eZero, uZero);                      // nie entladen
      break;
    }
  }
}

/*
  Saettigung: Der Regler fordert anhaltend mehr Laden (Psbu > Schwelle) bzw. mehr Entladen
  (Psbu < -Schwelle), die Batterieleistung bewegt sich aber nicht mehr in diese Richtung.
  Ursache egal (Leistungsgrenze Wechselrichter/Batterie, Phasen-Schutzregelung der Switchbox,
  Ladeendphase).  Solange die Batterie ihren bisherigen Hoechstwert um mindestens "folgt ab"
  uebertrifft, beginnt die Erkennungszeit neu - so loest ein normaler Lastsprung nichts aus.
  Einmal gemeldet, bleibt die Saettigung bestehen, solange die Batterie auf ihrem Niveau bleibt.
*/
void saturationUpdate(unsigned long nowMs) {
  const double thr = PV(P_SAT_PSBU);
  const double delta = PV(P_SAT_DELTA);
  const bool usable = batt.valid && grid.gridOn;
  int8_t dir = 0;
  if (usable) dir = ctrl.psbu > thr ? 1 : (ctrl.psbu < -thr ? -1 : 0);

  // geglaettete Batterieleistung (Zeitkonstante 3 s), damit Meldung und Halten nicht mit dem Messrauschen springen
  const double dt = (double)(nowMs - satLastMs);
  satLastMs = nowMs;
  satAvgW  += (batt.powerW - satAvgW)  * (dt > 3000.0 ? 1.0 : dt / (3000.0 + dt));
  satSlowW += (batt.powerW - satSlowW) * (dt > 20000.0 ? 1.0 : dt / (20000.0 + dt));

  // 1) Erkennen: Forderung steht an, die Batterie uebertrifft ihren bisherigen Hoechstwert aber nicht mehr
  if (dir != 0) {
    satLastDemandMs = nowMs;
    const double m = batt.powerW * dir;                   // Leistung in Forderungsrichtung
    const int8_t stateDir = satState == SAT_CHARGE ? 1 : (satState == SAT_DISCHARGE ? -1 : 0);
    if (dir != satDir) {                                  // neue Forderung oder Richtungswechsel
      satDir = dir;
      satWindowStartMs = nowMs;
      satPeakW = m;
      satWinSumW = 0; satWinCount = 0;
    } else if (stateDir == dir) {                         // schon gemeldet, Forderung in gleicher Richtung
      // Batterie steigt deutlich ueber ihr Niveau: Grenze ist weg.  3 s stabil, damit Messrauschen nichts ausloest.
      // Bezug ist das hoechste Niveau dieser Saettigung: Schwankt die Aufnahme der Batterie (BMS-Ladegrenze),
      // folgt das Niveau ihr, ein Wiederanstieg innerhalb des schon gesehenen Bereichs ist aber kein Austritt.
      const bool rise = satAvgW * dir >= satTopW + 2 * delta;
      if (!rise) satRiseMs = 0;
      else if (satRiseMs == 0) satRiseMs = nowMs;
      if (rise && elapsed(nowMs, satRiseMs, 3000UL)) {
        satState = SAT_NONE;
        satRiseMs = 0;
        satWindowStartMs = nowMs;                         // Erkennung beginnt frisch
        satPeakW = m;
        satWinSumW = 0; satWinCount = 0;
      }
    } else if (m < -delta) {                              // Batterie laeuft noch aus der Gegenrichtung zurueck
      // Beispiel: Laden wird an der SoC-Grenze auf 0 zurueckgenommen.  Das ist keine Leistungsgrenze.
      satWindowStartMs = nowMs;
      satPeakW = m;
      satWinSumW = 0; satWinCount = 0;
    } else if (m >= satPeakW + delta) {                   // neuer Hoechstwert: Batterie folgt
      // Verglichen wird mit dem bisherigen Hoechstwert, nicht mit dem letzten Wert.  Messrauschen und
      // Einbrueche taeuschen so kein "Folgen" vor.
      satWindowStartMs = nowMs;
      satPeakW = m;
      satWinSumW = 0; satWinCount = 0;
    } else {
      if (m > satPeakW) satPeakW = m;
      satWinSumW += m; satWinCount++;
      // nahe einer bekannten Grenze schnell, sonst erst nach laengerem Stillstand (SBU-Rampe abwarten)
      const bool nearLimit = satPeakW >= 0.85 * knownLimitW(dir);
      const double detectS = nearLimit ? PV(P_SAT_DETECT) : fmax(PV(P_SAT_DETECT), PV(P_SAT_SLOW));
      if (elapsed(nowMs, satWindowStartMs, (unsigned long)(detectS * 1000.0))) {
        satState = dir > 0 ? SAT_CHARGE : SAT_DISCHARGE;
        satPlateauW = satWinSumW / (double)satWinCount;   // Niveau = Mittelwert ueber das Erkennungsfenster
        satAvgW = satSlowW = satPlateauW * dir;           // Glaettungen dort aufsetzen
        satTopW = satPlateauW;
        satOnPlateauMs = nowMs;
        satEnterMs = nowMs;
        satRiseMs = 0;
        satStrongMs = 0;
        satProbe = false;
        satProbeRefMs = nowMs;                            // erste Pruefung ein Intervall nach der Erkennung
      }
    }
  } else {
    satDir = 0;
  }

  // 2) Halten: Die Meldung bleibt, solange die Batterie auf ihrem Niveau bleibt - auch wenn der Regler
  //    nichts mehr fordert, weil ein Zusatzverbraucher (Heizstab, Wallbox) den Ueberschuss aufnimmt.
  //    Sie faellt ab, wenn die Batterieleistung die Ruecknahmezeit lang merklich darunter liegt.
  if (satState != SAT_NONE) {
    const double sd = satState == SAT_CHARGE ? 1 : -1;
    const double level = satAvgW * sd;
    const bool demand = dir != 0 && dir == (int8_t)sd;              // Regler fordert weiter in Saettigungsrichtung
    if (satSlowW * sd > satPlateauW) satPlateauW = satSlowW * sd;     // Niveau nach oben nachfuehren, traege gegen Rauschen
    if (satPlateauW > satTopW) satTopW = satPlateauW;
    // Sinkt die Batterie, obwohl weiter mehr gefordert wird, ist die Grenze selbst gesunken (z. B. Ladeendphase
    // des BMS).  Dann bleibt die Saettigung bestehen und das Niveau folgt traege nach unten.
    // Nur bei deutlicher Forderung (Psbu > "Grenze senken ab"), die die Ruecknahmezeit lang anhaelt.  Eine
    // kleine Restforderung um die Regelmarge heisst dagegen: Verbraucher haben uebernommen - Niveau halten,
    // SaturationSurplus wird dann negativ und fordert die Ruecknahme.
    const bool strong = usable && ctrl.psbu * sd > PV(P_SAT_DOWN_W);
    if (!strong) satStrongMs = 0;
    else if (satStrongMs == 0) satStrongMs = nowMs;
    if (strong && elapsed(nowMs, satStrongMs, (unsigned long)(PV(P_SAT_RELEASE) * 1000.0)) && satSlowW * sd < satPlateauW)
      satPlateauW = satSlowW * sd;
    // Ruecknahme nur, wenn die Batterie nach der Mindesthaltezeit die Ruecknahmezeit lang mehr als den
    // Ruecknahme-Abstand unter ihrem Niveau liegt (Austritts-Hysterese).  Kleinere Einbrueche entstehen,
    // wenn Zusatzverbraucher zu viel uebernehmen; dafuer fordert SaturationSurplus die Ruecknahme.
    const bool holdMin = !elapsed(nowMs, satEnterMs, (unsigned long)(PV(P_SAT_MINHOLD) * 1000.0));
    // Ruecknahme-Abstand hoechstens das halbe Niveau (mindestens Delta): sonst ist er bei kleinem Niveau
    // (z. B. 350 W in der Ladeendphase) nie erreichbar, weil die Batterie nur bis 0 W sinken kann.
    const double band = fmin(PV(P_SAT_REL_BAND), fmax(delta, satPlateauW * 0.5));
    if (usable && (demand || holdMin || level >= satPlateauW - band)) satOnPlateauMs = nowMs;
    // Netz laeuft deutlich gegen die Saettigung (Lade-Saettigung, aber Netzbezug), ohne dass der Regler
    // weiter in Saettigungsrichtung fordert (wie beim Netzladen mit Sollleistung): sofort Ende
    const bool against = usable && !demand && -grid.powerW * sd > PV(P_SAT_FAST_W);
    if (!against) satAgainstMs = 0;
    else if (satAgainstMs == 0) satAgainstMs = nowMs;
    const bool fastEnd = against && elapsed(nowMs, satAgainstMs, 3000UL);
    if (fastEnd || elapsed(nowMs, satOnPlateauMs, (unsigned long)(PV(P_SAT_RELEASE) * 1000.0))) {
      satAgainstMs = 0;
      satState = SAT_NONE;
      satDir = 0;                                                     // Erkennung beginnt frisch (kein altes Fenster)
    }
  }

  // 3) Pruefphase (nur bei "charge"): Nimmt ein Zusatzverbraucher den Ueberschuss ab, kann die Batterie
  //    nicht mehr zeigen, dass sie mehr aufnehmen koennte - eine faelschlich erkannte Grenze haelt sich
  //    dann selbst.  Deshalb wird in festen Abstaenden SaturationSurplus kurz um den Abschlag gesenkt.
  //    Die Verbraucher nehmen zurueck, der Regler fordert mehr Laden, und steigt die Batterie deutlich
  //    ueber ihr Niveau, endet die Saettigung (Regel unter 1).  Bleibt sie am Niveau, war die Grenze echt.
  //    Der Zustand bleibt waehrend der Pruefung "charge".
  if (satState == SAT_CHARGE && PV(P_PROBE_INT) > 0) {
    if (satProbe) {
      if (elapsed(nowMs, satProbeRefMs, (unsigned long)(PV(P_PROBE_DUR) * 1000.0))) { satProbe = false; satProbeRefMs = nowMs; }
    } else if (elapsed(nowMs, satProbeRefMs, (unsigned long)(PV(P_PROBE_INT) * 1000.0))) {
      satProbe = true; satProbeRefMs = nowMs;
    }
  } else {
    satProbe = false;
  }

  // Gemeldeter Zustand: Eine Leistungsgrenze geht vor, sonst die SoC-Sperren.
  satOut = satState != SAT_NONE ? satState : (socFull ? (uint8_t)SAT_FULL : (socEmpty ? (uint8_t)SAT_EMPTY : (uint8_t)SAT_NONE));
  const bool sat = satOut != SAT_NONE;
  satPowerW   = sat ? fabs(satAvgW) : 0;                  // aktuelle (geglaettete) Batterieleistung
  satUnmetW   = sat ? fabs(ctrl.pdiff) : 0;               // nicht ausgeglichene Regelabweichung
  satLimitW   = (satOut == SAT_CHARGE || satOut == SAT_DISCHARGE) ? satPlateauW : 0;   // erkannte Leistungsgrenze

  // Stellgroesse fuer Zusatzverbraucher (Heizstab, Wallbox), mit Vorzeichen:
  //   + = so viel duerfen sie zusaetzlich nehmen,  - = so viel muessen sie zuruecknehmen.
  // Sie enthaelt den Abstand des Netzpunkts von der Regellage und - damit die Batterie Vorrang behaelt -
  // den Betrag, um den die Batterie unter ihr Niveau gefallen ist (z. B. weil ein Verbraucher zu viel nimmt).
  //   charge/discharge: Niveau = Leistungsgrenze.   full: Niveau 0, Entladen zaehlt als "zu viel genommen".
  //   empty: nur der Netzpunkt; Laden der Batterie hat Vorrang und wird nicht als verfuegbar gemeldet.
  if (satOut == SAT_CHARGE || satOut == SAT_DISCHARGE || satOut == SAT_FULL) {
    const double sd = satOut == SAT_DISCHARGE ? -1 : 1;
    const double plateau = satOut == SAT_FULL ? 0 : satPlateauW;
    double shortfall = plateau - satAvgW * sd - delta / 2;          // kleines Totband gegen Messrauschen
    if (shortfall < 0) shortfall = 0;
    satSurplusW = grid.powerW + sp.marginW - sd * shortfall;
  } else if (satOut == SAT_EMPTY) {
    satSurplusW = grid.powerW + sp.marginW;
  } else {
    satSurplusW = 0;
  }
  if (satProbe) satSurplusW -= PV(P_PROBE_OFF);         // Pruefphase: Verbraucher sollen zuruecknehmen
}

// Zustandswechsel sofort senden; Leistungen bei Aenderung >= 50 W (Surplus >= 25 W), hoechstens 1/s, und alle 10 s (HEARTBEAT_MS)
void publishSaturation(unsigned long nowMs) {
  if (!mqttClient.connected()) return;
  bool stateChanged = satOut != satPubState || satProbe != satPubProbe;
  bool valueChanged = (fabs(satPowerW - satPubPowerW) >= 50 || fabs(satUnmetW - satPubUnmetW) >= 50 ||
                       fabs(satSurplusW - satPubSurplusW) >= 25 || fabs(satLimitW - satPubLimitW) >= 50) && elapsed(nowMs, satPubMs, 1000UL);
  if (!stateChanged && !valueChanged && !elapsed(nowMs, satPubMs, HEARTBEAT_MS)) return;

  mqttClient.beginMessage("HomeBattery/Status/SaturationState");
  mqttClient.print(SAT_TXT[satOut]);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/Status/SaturationProbe");
  mqttClient.print(satProbe ? "true" : "false");
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/Status/SaturationPower");
  mqttClient.print(satPowerW, 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/Status/SaturationUnmet");
  mqttClient.print(satUnmetW, 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/Status/SaturationLimit");
  mqttClient.print(satLimitW, 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/Status/SaturationSurplus");
  mqttClient.print(satSurplusW, 0);
  mqttClient.endMessage();

  satPubState = satOut;
  satPubProbe = satProbe;
  satPubPowerW = satPowerW;
  satPubUnmetW = satUnmetW;
  satPubSurplusW = satSurplusW;
  satPubLimitW = satLimitW;
  satPubMs = nowMs;
}

void controlStep(unsigned long nowMs) {
  gridUpdateValidity(nowMs);
  adaptService(nowMs);
  selectSetpoints(nowMs);
  batteryUpdate(nowMs);

  CtrlIn in;
  in.mode = sp.mode;
  in.targetW = sp.targetW;
  if (batt.soc >= sp.maxSoc) socFull = true;
  else if (batt.soc <= sp.maxSoc - (int)PV(P_SOC_HYST)) socFull = false;
  in.full = socFull;
  // Min SoC: 0 schaltet die Sperre ab; liegt Min nicht unter Max, gilt nur Max
  const bool minActive = sp.minSoc > 0 && sp.minSoc < sp.maxSoc && msg305.seen;
  if (!minActive) socEmpty = false;
  else if (batt.soc <= sp.minSoc) socEmpty = true;
  else if (batt.soc >= sp.minSoc + (int)PV(P_SOC_HYST)) socEmpty = false;
  in.empty = socEmpty && !socFull;
  in.gridW = grid.powerW;
  in.battW = batt.powerW;
  in.marginW = sp.marginW;
  in.pvSurplus = cmd.pvSurplusW > sp.marginW;
  in.gridOn = grid.gridOn;
  in.gridValid = grid.valid;
  in.battValid = batt.valid;
  in.nowMs = nowMs;

  computeControl(in, ctrl);
  canSendMeter(ctrl.psbu);
  saturationUpdate(nowMs);

  Sample& sm = samples[sampleSeq % SAMPLE_RING];           // Messpunkt fuer den Verlauf
  sm.ms = nowMs;
  sm.gridW = (int16_t)constrain(grid.powerW, -32000.0, 32000.0);
  sm.battW = (int16_t)constrain(batt.powerW, -32000.0, 32000.0);
  sm.psbu  = (int16_t)constrain(ctrl.psbu, -32000.0, 32000.0);
  sm.src   = batt.valid ? batt.source : (uint8_t)SRC_BATT_NONE;
  sampleSeq++;

  digitalWrite(BC_PIN_RELAY1, sp.balancerOn ? HIGH : LOW);
  digitalWrite(BC_PIN_RELAY2, sp.balancerOn ? HIGH : LOW);
}

/* ====================================================================== */
/*  MQTT-Ausgabe mit Totband und Mindestintervall                          */
/* ====================================================================== */

void publishValue(uint8_t id, double value, unsigned long nowMs, bool tick) {
  PubItem& it = pub[id];
  bool due;
  if (!it.sent) {
    due = true;
  } else if (elapsed(nowMs, it.lastMs, it.heartbeatMs)) {
    due = true;
  } else if (debugMode && it.debugFast && tick) {
    due = true;
  } else {
    double diff = fabs(value - it.last);
    due = diff > 0 && diff >= it.deadband && elapsed(nowMs, it.lastMs, it.minGapMs);
  }
  if (!due) return;

  mqttClient.beginMessage(it.topic);
  if (it.asBool) mqttClient.print(value != 0 ? "true" : "false");
  else mqttClient.print(value, (int)it.decimals);
  mqttClient.endMessage();

  it.last = value;
  it.lastMs = nowMs;
  it.sent = true;
}

// tick = in diesem Durchlauf lief ein Regelschritt (fuer den Debug-Modus)
void publishAll(unsigned long nowMs, bool tick) {
  if (!mqttClient.connected()) return;

  publishValue(PUB_GRID_ON, grid.gridOn ? 1 : 0, nowMs, tick);
  publishValue(PUB_WATCHDOG, watchdogBit ? 1 : 0, nowMs, tick);
  publishValue(PUB_GRID_POWER, -grid.powerW, nowMs, tick);          // + = Bezug
  publishValue(PUB_PSBU, ctrl.psbu, nowMs, tick);
  publishValue(PUB_PDIFF, ctrl.pdiff, nowMs, tick);
  publishValue(PUB_AGE_SHM, ageSeconds(nowMs, grid.rxMs), nowMs, tick);
  publishValue(PUB_AGE_MQTT_POWER, ageSeconds(nowMs, cmd.powerRxMs), nowMs, tick);
  publishValue(PUB_AGE_MQTT_MODE, ageSeconds(nowMs, cmd.modeRxMs), nowMs, tick);
  publishValue(PUB_AGE_SHELLY, ageSeconds(nowMs, cmd.shellyRxMs), nowMs, tick);
  publishValue(PUB_AGE_356, ageSeconds(nowMs, msg356.rxMs), nowMs, tick);
  publishValue(PUB_CTRL_MODE, sp.mode, nowMs, tick);
  publishValue(PUB_CTRL_TARGET, sp.targetW, nowMs, tick);
  publishValue(PUB_CTRL_SOURCE, sp.source, nowMs, tick);
  publishValue(PUB_CTRL_STATE, ctrl.state, nowMs, tick);
  publishValue(PUB_CTRL_MAX_SOC, sp.maxSoc, nowMs, tick);
  publishValue(PUB_CTRL_MIN_SOC, sp.minSoc, nowMs, tick);
  publishValue(PUB_BATT_REJECTS, battRejects, nowMs, tick);

  // Batteriewerte erst, wenn 0x305 mindestens einmal empfangen wurde 
  if (!msg305.seen) return;
  publishValue(PUB_VOLTAGE, msg305.batV * 0.1, nowMs, tick);
  publishValue(PUB_AMPERE, msg305.batA * 0.1, nowMs, tick);
  publishValue(PUB_TEMPERATURE, msg305.batT * 0.1, nowMs, tick);
  publishValue(PUB_SOC, msg305.batSOC * 0.1, nowMs, tick);
  publishValue(PUB_POWER, -batt.powerW, nowMs, tick);               // + = Entladen
  publishValue(PUB_POWER_IN, batt.powerInW, nowMs, tick);
  publishValue(PUB_POWER_OUT, batt.powerOutW, nowMs, tick);
  publishValue(PUB_ENERGY_IN, batt.energyInKWh, nowMs, tick);
  publishValue(PUB_ENERGY_OUT, batt.energyOutKWh, nowMs, tick);
  publishValue(PUB_AGE_305, ageSeconds(nowMs, msg305.rxMs), nowMs, tick);
}

/* ====================================================================== */
/*  MQTT: Stoerungen und Zustaende (bei Aenderung und alle 10 s)           */
/*    HomeBattery/Status/Problem      true/false  (SBU-Failure oder BMS-Alarm)
      HomeBattery/Status/SbuState     ---, Operating, Warning, Failure
      HomeBattery/Status/SbuError     Fehlernummer des SBU (0 = keiner)
      HomeBattery/Status/BmsAlarms    {"seen":1,"count":1,"bits":2,"list":["HighVoltage"]}
      HomeBattery/Status/BmsWarnings  wie BmsAlarms
      HomeBattery/Status/ChargeVoltageLimit     Ladeschlussspannung laut BMS (0x351) [V]
      HomeBattery/Status/ChargeCurrentLimit     Ladestromgrenze laut BMS [A]
      HomeBattery/Status/ChargePowerLimit       Ladestromgrenze x Batteriespannung [W]
      HomeBattery/Status/DischargeCurrentLimit  Entladestromgrenze laut BMS [A]
      HomeBattery/Status/DischargeVoltageLimit  Entladeschlussspannung laut BMS [V]
                                      (nur solange 0x351 empfangen wird; sonst laufen sie in HA ab)
      HomeBattery/Status/SaturationState  none, charge, discharge, full, empty (sofort bei Wechsel)
      HomeBattery/Status/SaturationProbe  true waehrend der Pruefphase bei "charge" (sofort bei Wechsel)
      HomeBattery/Status/SaturationPower  Leistung, bei der die Batterie haengt [W]
      HomeBattery/Status/SaturationUnmet  nicht ausgeglichene Regelabweichung [W]
      HomeBattery/Status/SaturationLimit  erkannte Leistungsgrenze [W], nur bei charge/discharge, sonst 0
      HomeBattery/Status/SaturationSurplus  Stellgroesse fuer Zusatzverbraucher [W], mit Vorzeichen:
                                            + = darf mehr nehmen, - = muss zuruecknehmen (Batterie hat Vorrang) */
/* ====================================================================== */

void publishBmsList(const char* topic, uint16_t bits) {
  static char list[200];
  uint8_t count = bmsListText(bits, list, sizeof(list), "\",\"");
  mqttClient.beginMessage(topic);
  mqttClient.print("{\"seen\":");   mqttClient.print(msg35A.seen ? 1.0 : 0.0, 0);
  mqttClient.print(",\"count\":");  mqttClient.print((double)count, 0);
  mqttClient.print(",\"bits\":");   mqttClient.print((double)bits, 0);
  mqttClient.print(",\"list\":[");
  if (list[0]) { mqttClient.print("\""); mqttClient.print(list); mqttClient.print("\""); }
  mqttClient.print("]}");
  mqttClient.endMessage();
}

/*  MQTT: Diagnose (alle 10 s)
      HomeBattery/DiagVals/Version       Firmware-Version, z. B. 2.1.0
      HomeBattery/DiagVals/Uptime        Laufzeit seit dem Start [s]
      HomeBattery/DiagVals/ResetReason   power-on, watchdog, software, lowmem, brown-out, reset-pin, unknown
      HomeBattery/DiagVals/ResetFlags    Reset-Register RSTSR0/RSTSR1/RSTSR2 (hex), zur Kontrolle
      HomeBattery/DiagVals/HangStep      bei Watchdog-Reset: Programmteil, in dem es hing; sonst "-"
      HomeBattery/DiagVals/WdtResets     Zahl der Watchdog-Resets (EEPROM, bleibt erhalten)
      HomeBattery/DiagVals/Boots         Zahl der Starts (EEPROM)
      HomeBattery/DiagVals/FreeRam       freier RAM zwischen Heap und Stack [Byte]
      HomeBattery/DiagVals/LoopMax       laengster Schleifendurchlauf der letzten 10 s [ms]        */
void publishDiag(unsigned long nowMs) {
  if (!mqttClient.connected() || !elapsed(nowMs, diagPubMs, HEARTBEAT_MS)) return;
  diagPubMs = nowMs;
  mqttClient.beginMessage("HomeBattery/DiagVals/Version");
  mqttClient.print(BATTCTRL_VERSION);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/Uptime");
  mqttClient.print((double)((nowMs - bootMs) / 1000UL), 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/ResetReason");
  mqttClient.print(RR_TXT[resetReason]);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/ResetFlags");
  mqttClient.print(resetFlagsTxt);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/HangStep");
  mqttClient.print(lastHangStep >= 0 ? STEP_TXT[lastHangStep] : "-");
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/WdtResets");
  mqttClient.print((double)resetStats.wdtResets, 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/Boots");
  mqttClient.print((double)resetStats.boots, 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/FreeRam");
  mqttClient.print((double)freeRamBytes(), 0);
  mqttClient.endMessage();
  mqttClient.beginMessage("HomeBattery/DiagVals/LoopMax");
  mqttClient.print((double)(loopMaxMs > loopMaxCurMs ? loopMaxMs : loopMaxCurMs), 0);
  mqttClient.endMessage();
}

// Bekannte Leistungsgrenze in Forderungsrichtung (dir +1 Laden, -1 Entladen): Wechselrichter und, falls
// 0x351 da ist, Strombegrenzung des BMS.  Die Batterie gilt als "an der Grenze" ab 85 % davon.
double knownLimitW(int8_t dir) {
  double lim = PV(P_SAT_INV_W);
  if (msg351.ok) {
    const double cl = (dir > 0 ? msg351.ccl : msg351.dcl) * 0.1;
    const double w = cl * battVoltageV();
    if (w > 0 && w < lim) lim = w;
  }
  return lim;
}

// Ladeleistungsgrenze aus 0x351: CCL x aktuelle Batteriespannung (0x305, sonst 0x356, sonst Ladeschlussspannung)
double battVoltageV() {
  return msg305.seen ? msg305.batV * 0.1 : msg356.seen ? msg356.batV * 0.01 : msg351.cvl * 0.1;
}
double chargePowerLimitW() {
  return msg351.ccl * 0.1 * battVoltageV();
}

void publishStatus(unsigned long nowMs) {
  if (!mqttClient.connected()) return;
  uint32_t sig = ((uint32_t)msg35A.alarms << 16) ^ msg35A.warnings ^ ((uint32_t)msg306.batEm << 8) ^
                 ((uint32_t)msg306.batOs << 28) ^ (msg35A.seen ? 0x1000000UL : 0) ^ (msg306.seen ? 0x2000000UL : 0) ^
                 (msg351.ok ? (((uint32_t)(uint16_t)msg351.ccl << 3) ^ ((uint32_t)msg351.cvl << 11) ^
                               ((uint32_t)(uint16_t)msg351.dcl << 17) ^ ((uint32_t)msg351.dvl << 5) ^ 0x4000000UL) : 0);
  if (sig == lastStatusSig && !elapsed(nowMs, lastStatusPubMs, HEARTBEAT_MS)) return;
  lastStatusSig = sig;
  lastStatusPubMs = nowMs;

  mqttClient.beginMessage("HomeBattery/Status/Problem");
  mqttClient.print(statusProblem() ? "true" : "false");
  mqttClient.endMessage();

  if (msg306.seen) {
    mqttClient.beginMessage("HomeBattery/Status/SbuState");
    mqttClient.print(sbuStateText(msg306.batOs));
    mqttClient.endMessage();

    mqttClient.beginMessage("HomeBattery/Status/SbuError");
    mqttClient.print((double)msg306.batEm, 0);
    mqttClient.endMessage();
  }
  publishBmsList("HomeBattery/Status/BmsAlarms", msg35A.alarms);
  publishBmsList("HomeBattery/Status/BmsWarnings", msg35A.warnings);

  if (msg351.ok) {
    mqttClient.beginMessage("HomeBattery/Status/ChargeVoltageLimit");
    mqttClient.print(msg351.cvl * 0.1, 1);
    mqttClient.endMessage();
    mqttClient.beginMessage("HomeBattery/Status/ChargeCurrentLimit");
    mqttClient.print(msg351.ccl * 0.1, 1);
    mqttClient.endMessage();
    mqttClient.beginMessage("HomeBattery/Status/ChargePowerLimit");
    mqttClient.print(chargePowerLimitW(), 0);
    mqttClient.endMessage();
    mqttClient.beginMessage("HomeBattery/Status/DischargeCurrentLimit");
    mqttClient.print(msg351.dcl * 0.1, 1);
    mqttClient.endMessage();
    mqttClient.beginMessage("HomeBattery/Status/DischargeVoltageLimit");
    mqttClient.print(msg351.dvl * 0.1, 1);
    mqttClient.endMessage();
  }
}

/* ====================================================================== */
/*  Einstellungen im EEPROM                                                */
/* ====================================================================== */

static uint16_t bytesSum(const void* p, size_t n) {
  const uint8_t* b = (const uint8_t*)p;
  uint16_t sum = 0x5A5A;
  for (size_t i = 0; i < n; i++) sum = (uint16_t)(sum * 31 + b[i]);
  return sum;
}
static uint16_t persistSum(const Persist& d)       { return bytesSum(&d, offsetof(Persist, sum)); }
static uint16_t persistExtSum(const PersistExt& d) { return bytesSum(&d, offsetof(PersistExt, sum)); }

// gespeicherten Wert einem Parameter zuordnen (ueber den Kurznamen)
static void paramRestore(char* key, float v) {
  key[2] = 0;
  for (uint8_t i = 0; i < P_COUNT; i++)
    if (!strcmp(key, params[i].key)) params[i].val = constrain((double)v, params[i].minV, params[i].maxV);
}

void settingsDefaults() {
  for (uint8_t i = 0; i < P_COUNT; i++) params[i].val = params[i].def;
  hand.mode = 1; hand.targetW = 0; hand.maxSoc = CFG_MAX_SOC_DEFAULT; hand.balancerOn = true;
  srcSelect = SEL_AUTO;
  useShelly = USE_SHELLY_DEFAULT;
  strncpy(scheduleFile, SCHEDULE_FILE_DEFAULT, sizeof(scheduleFile) - 1);
  scheduleFile[sizeof(scheduleFile) - 1] = 0;
}

void settingsSave() {
  Persist d;
  memset(&d, 0, sizeof(d));
  d.magic = PERSIST_MAGIC;
  d.count = P_COUNT < 16 ? P_COUNT : 16;
  for (uint8_t i = 0; i < d.count; i++) {
    strncpy(d.key[i], params[i].key, 2);
    d.val[i] = (float)params[i].val;
  }
  d.sel = srcSelect;
  d.handMode = (int8_t)hand.mode;
  d.handTargetW = (int16_t)hand.targetW;
  d.handMaxSoc = (uint8_t)hand.maxSoc;
  d.handBalancer = hand.balancerOn;
  d.useShelly = useShelly;
  strncpy(d.filePath, scheduleFile, sizeof(d.filePath) - 1);
  d.sum = persistSum(d);
  EEPROM.put(0, d);

  PersistExt e;
  memset(&e, 0, sizeof(e));
  e.magic = PERSIST_EXT_MAGIC;
  e.count = P_COUNT > 16 ? (P_COUNT - 16 < 16 ? P_COUNT - 16 : 16) : 0;
  for (uint8_t k = 0; k < e.count; k++) {
    strncpy(e.key[k], params[16 + k].key, 2);
    e.val[k] = (float)params[16 + k].val;
  }
  e.sum = persistExtSum(e);
  EEPROM.put(EEPROM_ADDR_PERSIST_EXT, e);
  settingsDirty = false;
  Serial.println(F("Einstellungen gespeichert"));
}

// ungueltiger oder leerer Speicher -> Standardwerte
void settingsLoad() {
  settingsDefaults();
  Persist d;
  EEPROM.get(0, d);
  if (d.magic != PERSIST_MAGIC || d.sum != persistSum(d)) {
    Serial.println(F("Einstellungen: nichts Gespeichertes, Standardwerte"));
    return;
  }
  for (uint8_t k = 0; k < d.count && k < 16; k++) paramRestore(d.key[k], d.val[k]);
  PersistExt e;
  EEPROM.get(EEPROM_ADDR_PERSIST_EXT, e);
  if (e.magic == PERSIST_EXT_MAGIC && e.sum == persistExtSum(e))
    for (uint8_t k = 0; k < e.count && k < 16; k++) paramRestore(e.key[k], e.val[k]);
  srcSelect = d.sel <= (uint8_t)SEL_HAND ? d.sel : (uint8_t)SEL_AUTO;
  hand.mode = constrain((int)d.handMode, 0, 2);
  hand.targetW = constrain((int)d.handTargetW, -(int)TARGET_POWER_MAX, (int)TARGET_POWER_MAX);
  hand.maxSoc = constrain((int)d.handMaxSoc, 10, 100);
  hand.balancerOn = d.handBalancer != 0;
  useShelly = d.useShelly != 0;
  d.filePath[sizeof(d.filePath) - 1] = 0;
  if (d.filePath[0] == '/') strcpy(scheduleFile, d.filePath);
  Serial.println(F("Einstellungen geladen"));
}

// eine Einstellung aus /api/set uebernehmen; false = unbekannter Schluessel
bool applySetting(const char* key, const char* value) {
  const double x = atof(value);
  const bool on = x != 0;

  if (!strcmp(key, "save"))  { settingsSave(); return true; }
  if (!strcmp(key, "reset")) { settingsDefaults(); settingsSave(); scheduleReload = true; return true; }
  if (!strcmp(key, "reload")) { scheduleReload = true; return true; }
  if (!strcmp(key, "adapt"))  { if (on) adaptStart(); else adaptStop("abgebrochen (Weboberflaeche)"); return true; }
  if (!strcmp(key, "fp")) {                                                      // Pfad der Zeitplan-Datei
    if (value[0] != '/' || strlen(value) >= sizeof(scheduleFile)) return false;
    strcpy(scheduleFile, value);
    scheduleReload = true;
    settingsDirty = true;
    return true;
  }
  if (!strcmp(key, "dbg"))   { debugMode = on; return true; }                  // wird nicht gespeichert
  if (!strcmp(key, "led"))   { ledOn = on; digitalWrite(BC_PIN_LED, on ? HIGH : LOW); return true; }

  if (!strcmp(key, "sel"))      srcSelect = (uint8_t)constrain((int)x, 0, 2);
  else if (!strcmp(key, "hm"))  hand.mode = constrain((int)x, 0, 2);
  else if (!strcmp(key, "ht"))  hand.targetW = constrain((int)x, -(int)TARGET_POWER_MAX, (int)TARGET_POWER_MAX);
  else if (!strcmp(key, "hs"))  hand.maxSoc = constrain((int)x, 10, 100);
  else if (!strcmp(key, "hb"))  hand.balancerOn = on;
  else if (!strcmp(key, "sh"))  useShelly = on;
  else {
    uint8_t i = 0;
    while (i < P_COUNT && strcmp(key, params[i].key)) i++;
    if (i >= P_COUNT) return false;
    params[i].val = constrain(x, params[i].minV, params[i].maxV);
  }
  settingsDirty = true;
  return true;
}

/* ====================================================================== */
/*  Webserver:  /  Seite,  /api/state  Daten,  /api/meta  Parameterliste,  */
/*              /api/set?schluessel=wert[&...]  Einstellung aendern        */
/* ====================================================================== */

static void httpHeader(Print& p, const char* status, const char* type) {
  p.print(F("HTTP/1.1 ")); p.print(status);
  p.print(F("\r\nContent-Type: ")); p.print(type);
  p.print(F("\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n"));
}

static void jKey(Print& p, const char* k) { p.print(F(",\"")); p.print(k); p.print(F("\":")); }
static void jNum(Print& p, const char* k, double v, uint8_t dec) { jKey(p, k); p.print(v, (int)dec); }
static void jInt(Print& p, const char* k, long v) { jKey(p, k); p.print(v); }
static void jStr(Print& p, const char* k, const char* v) {
  jKey(p, k);
  p.print('"');
  for (; *v; v++) {
    if (*v == '"' || *v == '\\') p.print('\\');
    if ((uint8_t)*v >= 0x20) p.print(*v);
  }
  p.print('"');
}

// since = Zaehlerstand, bis zu dem die Seite die Messpunkte schon hat
void sendStateJson(Print& p, unsigned long nowMs, uint32_t since) {
  httpHeader(p, "200 OK", "application/json; charset=utf-8");
  p.print(F("{\"v\":2"));
  jInt(p, "up", nowMs / 1000UL);
  jInt(p, "ms", nowMs);                   jInt(p, "t", timeStatus() != timeNotSet ? (long)now() : 0);
  jInt(p, "src", sp.source);              jInt(p, "sel", srcSelect);
  jInt(p, "mode", sp.mode);               jNum(p, "target", sp.targetW, 0);
  jInt(p, "maxSoc", sp.maxSoc);           jNum(p, "margin", sp.marginW, 0);
  jStr(p, "stateTxt", CTRL_STATE_TXT[ctrl.state]);
  jInt(p, "full", socFull);               jInt(p, "empty", socEmpty);           jInt(p, "minSoc", sp.minSoc);
  jInt(p, "gridOn", grid.gridOn);         jInt(p, "gridValid", grid.valid);
  jNum(p, "grid", grid.powerW, 0);        jNum(p, "draw", grid.drawW, 0);       jNum(p, "feed", grid.feedW, 0);
  jInt(p, "kwhDraw", grid.drawKWh);       jInt(p, "kwhFeed", grid.feedKWh);
  jNum(p, "batt", batt.powerW, 0);        jInt(p, "battValid", batt.valid);
  jStr(p, "battSrc", BATT_SRC_TXT[batt.source]);
  jNum(p, "soc", msg305.seen ? msg305.batSOC * 0.1 : batt.soc, 1);
  jNum(p, "u", msg305.batV * 0.1, 1);     jNum(p, "i", msg305.batA * 0.1, 1);   jNum(p, "temp", msg305.batT * 0.1, 1);
  // beide CAN-Messungen der Batterieleistung einzeln (+ = Laden), zum Vergleich
  jNum(p, "p305", (double)((long)msg305.batV * -(long)msg305.batA / 100), 0);
  jNum(p, "p356", (double)((long)msg356.batV * (long)msg356.batA / 1000), 0);
  jNum(p, "u356", msg356.batV * 0.01, 2); jNum(p, "i356", msg356.batA * 0.1, 1);
  jNum(p, "iv305", msg305.intervalMs, 0); jNum(p, "iv356", msg356.intervalMs, 0);   jInt(p, "ok356", msg356.ok);
  jInt(p, "rej", battRejects);            jNum(p, "rejAge", battRejects ? ageSeconds(nowMs, battRejectLastMs) : -1, 0);
  jNum(p, "up", (double)((nowMs - bootMs) / 1000UL), 0);  jStr(p, "rr", RR_TXT[resetReason]);
  jStr(p, "hang", lastHangStep >= 0 ? STEP_TXT[lastHangStep] : "-");  jInt(p, "wdtN", (int)resetStats.wdtResets);
  jInt(p, "boots", (int)resetStats.boots);  jNum(p, "ram", (double)freeRamBytes(), 0);
  jInt(p, "ok351", msg351.ok);            jNum(p, "cvl", msg351.cvl * 0.1, 1);   jNum(p, "ccl", msg351.ccl * 0.1, 1);
  jNum(p, "dcl", msg351.dcl * 0.1, 1);     jNum(p, "dvl", msg351.dvl * 0.1, 1);   jNum(p, "cpl", msg351.ok ? chargePowerLimitW() : 0, 0);
  jInt(p, "seen356", msg356.seen);        jNum(p, "a356", ageSeconds(nowMs, msg356.rxMs), 1);
  jInt(p, "soh", msg306.batSOH);          jInt(p, "err", msg306.batEm);
  jInt(p, "sbuOs", msg306.batOs);         jStr(p, "sbuState", msg306.seen ? sbuStateText(msg306.batOs) : "keine Daten");
  jInt(p, "sbuCp", msg306.batCp);         jInt(p, "problem", statusProblem());
  jInt(p, "seen35A", msg35A.seen);
  static char list[200];
  bmsListText(msg35A.alarms, list, sizeof(list), ", ");    jStr(p, "alarms", list);
  bmsListText(msg35A.warnings, list, sizeof(list), ", ");  jStr(p, "warnings", list);
  jStr(p, "fp", scheduleFile);            jInt(p, "schedErr", scheduleErrorLine);
  jNum(p, "psbu", ctrl.psbu, 0);          jNum(p, "pdiff", ctrl.pdiff, 0);
  jNum(p, "eIn", batt.energyInKWh, 3);    jNum(p, "eOut", batt.energyOutKWh, 3);
  jInt(p, "mqtt", mqttClient.connected() ? 1 : 0);
  jInt(p, "ok305", msg305.ok);
  jNum(p, "a305", ageSeconds(nowMs, msg305.rxMs), 1);
  jNum(p, "aSh", ageSeconds(nowMs, cmd.shellyRxMs), 1);
  jNum(p, "aShm", ageSeconds(nowMs, grid.rxMs), 1);
  jNum(p, "aMqtt", ageSeconds(nowMs, cmd.powerRxMs), 1);
  jInt(p, "dbg", debugMode);              jInt(p, "sh", useShelly);             jInt(p, "led", ledOn);
  jInt(p, "hm", hand.mode);               jInt(p, "ht", hand.targetW);
  jInt(p, "hs", hand.maxSoc);             jInt(p, "hb", hand.balancerOn);
  jInt(p, "bal", sp.balancerOn);          // tatsaechlicher Zustand der Balancer-Ausgaenge (Pins 6/7)
  jInt(p, "dirty", settingsDirty);
  jInt(p, "adapt", adaptActive);          jInt(p, "adaptS", adaptActive ? (nowMs - adaptStartMs) / 1000UL : 0);
  jInt(p, "adaptMaxS", (long)(PV(P_ADAPT_HOURS) * 3600.0));
  jInt(p, "adaptAge", adaptAgeDays());    jInt(p, "adaptKnown", adaptLastDone != 0);
  jInt(p, "adaptT", (long)adaptLastDone);  // Zeitpunkt des letzten Abschlusses (Arduino-Uhr, Winterzeit), 0 = keiner
  jInt(p, "timeOk", timeValid());         jStr(p, "adaptEnd", adaptLastEnd);
  jNum(p, "satL", satLimitW, 0);
  jInt(p, "sat", satOut);                 jNum(p, "satP", satPowerW, 0);        jNum(p, "satU", satUnmetW, 0);        jInt(p, "satProbe", satProbe);        jNum(p, "satS", satSurplusW, 0);
  jNum(p, "tick", shmIntervalMs, 0);      jInt(p, "loopMax", loopMaxMs > loopMaxCurMs ? loopMaxMs : loopMaxCurMs);
  jInt(p, "schedRows", scheduleRows);     jInt(p, "schedActive", scheduleActive);
  p.print(F(",\"p\":["));
  for (uint8_t i = 0; i < P_COUNT; i++) {
    if (i) p.print(',');
    p.print(params[i].val, (int)params[i].dec);
  }
  p.print(']');

  // neue Messpunkte seit "since": [ms, Netz, Batterie, Psbu, Quelle der Batterieleistung]
  if (since > sampleSeq) since = sampleSeq;
  if (sampleSeq - since > SAMPLE_RING) since = sampleSeq - SAMPLE_RING;
  jInt(p, "seq", sampleSeq);
  p.print(F(",\"s\":["));
  for (uint32_t i = since; i < sampleSeq; i++) {
    const Sample& sm = samples[i % SAMPLE_RING];
    if (i != since) p.print(',');
    p.print('['); p.print((unsigned long)sm.ms); p.print(','); p.print((int)sm.gridW); p.print(',');
    p.print((int)sm.battW); p.print(','); p.print((int)sm.psbu); p.print(','); p.print((int)sm.src); p.print(']');
  }
  p.print(F("]}"));
}

void sendMetaJson(Print& p) {
  httpHeader(p, "200 OK", "application/json; charset=utf-8");
  p.print(F("{\"p\":["));
  for (uint8_t i = 0; i < P_COUNT; i++) {
    const Param& m = params[i];
    p.print(i ? F(",{\"d\":") : F("{\"d\":"));
    p.print((int)m.dec);
    jStr(p, "k", m.key);  jStr(p, "n", m.name);  jStr(p, "u", m.unit);
    jNum(p, "min", m.minV, m.dec);  jNum(p, "max", m.maxV, m.dec);
    jNum(p, "st", m.step, 2);       jNum(p, "def", m.def, m.dec);
    p.print('}');
  }
  p.print(F("]}"));
}

// %XX und + in einem Wert an Ort und Stelle dekodieren
void urlDecode(char* s) {
  char* o = s;
  for (; *s; s++) {
    if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
      char hex[3] = { s[1], s[2], 0 };
      *o++ = (char)strtol(hex, NULL, 16);
      s += 2;
    } else {
      *o++ = (*s == '+') ? ' ' : *s;
    }
  }
  *o = 0;
}

// "a=1&b=2" aus der Anfragezeile uebernehmen (Zeichenkette wird dabei zerlegt)
void applyQuery(char* q) {
  while (q && *q) {
    char* next = strchr(q, '&');
    if (next) *next++ = 0;
    char* eq = strchr(q, '=');
    if (eq) { *eq = 0; urlDecode(eq + 1); applySetting(q, eq + 1); }
    q = next;
  }
}

void httpService(unsigned long nowMs) {
  EthernetClient client = server.available();
  if (!client) return;

  // nur die erste Zeile (GET <Pfad> HTTP/1.1) interessiert; Rest verwerfen, mit Timeout
  static char req[160];
  uint8_t n = 0;
  bool firstLine = true, lineBlank = true, done = false;
  unsigned long t0 = millis();
  while (client.connected() && !done && !elapsed(millis(), t0, HTTP_TIMEOUT_MS)) {
    while (client.available() && !done) {
      char c = (char)client.read();
      if (c == '\n') {
        if (lineBlank) done = true;                 // Leerzeile = Ende des Request-Kopfes
        firstLine = false;
        lineBlank = true;
      } else if (c != '\r') {
        lineBlank = false;
        if (firstLine && n < sizeof(req) - 1) req[n++] = c;
      }
    }
  }
  req[n] = 0;

  // Pfad und Query herausloesen
  char* path = strchr(req, ' ');
  path = path ? path + 1 : req;
  char* end = strchr(path, ' ');
  if (end) *end = 0;
  char* query = strchr(path, '?');
  if (query) *query++ = 0;

  PageBuf page(client);
  if (!strcmp(path, "/")) {
    httpHeader(page, "200 OK", "text/html; charset=utf-8");
    page.write((const uint8_t*)PAGE_HTML, sizeof(PAGE_HTML) - 1);
  } else if (!strcmp(path, "/api/state")) {
    const char* sinceArg = query ? strstr(query, "since=") : NULL;
    sendStateJson(page, nowMs, sinceArg ? strtoul(sinceArg + 6, NULL, 10) : sampleSeq);
  } else if (!strcmp(path, "/api/meta")) {
    sendMetaJson(page);
  } else if (!strcmp(path, "/api/set")) {
    applyQuery(query);
    sendStateJson(page, nowMs, sampleSeq);
  } else if (!strcmp(path, "/favicon.ico")) {
    httpHeader(page, "204 No Content", "text/plain");
  } else {
    httpHeader(page, "404 Not Found", "text/plain");
  }
  wdtRefresh();
  page.send();
  delay(1);
  client.stop();
}

/* ====================================================================== */
/*  NTP                                                                    */
/* ====================================================================== */

void sendNTPpacket(IPAddress& address) {
  memset(ntpBuffer, 0, NTP_PACKET_SIZE);
  ntpBuffer[0] = 0b11100011;   // LI, Version, Mode
  ntpBuffer[1] = 0;            // Stratum
  ntpBuffer[2] = 6;            // Polling Interval
  ntpBuffer[3] = 0xEC;         // Peer Clock Precision
  ntpBuffer[12] = 49;
  ntpBuffer[13] = 0x4E;
  ntpBuffer[14] = 49;
  ntpBuffer[15] = 52;
  udpNtp.beginPacket(address, 123);
  udpNtp.write(ntpBuffer, NTP_PACKET_SIZE);
  udpNtp.endPacket();
}

time_t getNtpTimeRaw();
time_t getNtpTime() {
  const uint8_t prevStep = hangStep;
  setStep(STEP_NTP);
  wdtRefresh();
  time_t t = getNtpTimeRaw();
  setStep(prevStep);
  return t;
}

time_t getNtpTimeRaw() {
  while (udpNtp.parsePacket() > 0) ;   // alte Pakete verwerfen
  sendNTPpacket(timeServer);
  uint32_t beginWait = millis();
  while (millis() - beginWait < 1500) {
    int size = udpNtp.parsePacket();
    if (size >= NTP_PACKET_SIZE) {
      udpNtp.read(ntpBuffer, NTP_PACKET_SIZE);
      unsigned long secsSince1900 = ((unsigned long)ntpBuffer[40] << 24) | ((unsigned long)ntpBuffer[41] << 16) |
                                    ((unsigned long)ntpBuffer[42] << 8) | (unsigned long)ntpBuffer[43];
      return secsSince1900 - 2208988800UL + timeZone * SECS_PER_HOUR;
    }
  }
  Serial.println(F("NTP: keine Antwort"));
  return 0;
}

/* ====================================================================== */
/*  setup / loop                                                           */
/* ====================================================================== */

// Lebenszeichen auf Serial: zeigt auf einen Blick, was laeuft und was fehlt
void printStatus(unsigned long nowMs) {
  Serial.print(F("t=")); Serial.print(nowMs / 1000UL);
  Serial.print(F("s Modus=")); Serial.print(sp.mode);
  Serial.print(F(" Target=")); Serial.print(sp.targetW, 0);
  Serial.print(F(" Quelle=")); Serial.print(SP_SRC_TXT[sp.source]);
  Serial.print(F(" | Netz=")); Serial.print(grid.powerW, 0);
  Serial.print(grid.valid ? F("W") : F("W(ungueltig)"));
  Serial.print(F(" Batt=")); Serial.print(batt.powerW, 0);
  Serial.print(batt.valid ? F("W") : F("W(alt)"));
  Serial.print(F(" SoC=")); Serial.print(batt.soc);
  Serial.print(F(" | Psbu=")); Serial.print(ctrl.psbu, 0);
  Serial.print(F(" [")); Serial.print(CTRL_STATE_TXT[ctrl.state]);
  Serial.print(F("] | MQTT=")); Serial.print(mqttClient.connected() ? 1 : 0);
  Serial.print(F(" 0x305=")); Serial.print(msg305.ok ? 1 : 0);
  Serial.print(F(" IP=")); Serial.println(Ethernet.localIP());
}

// Neustartgrund aus den Reset-Registern des RA4M1 lesen und die Flags fuer das naechste Mal loeschen
void readResetReason() {
  lastHangStep = (hangMagic == HANG_MAGIC && hangStep < STEP_COUNT) ? (int8_t)hangStep : -1;
#if BC_HAS_WDT
  const uint8_t  r0 = R_SYSTEM->RSTSR0;      // Bit 0 Power-on, Bit 1-3 Spannungsueberwachung
  const uint16_t r1 = R_SYSTEM->RSTSR1;      // Bit 0 IWDT, Bit 1 WDT, Bit 2 Software
  const uint8_t  r2 = R_SYSTEM->RSTSR2;      // Bit 0: 0 = Kaltstart, 1 = Warmstart
  snprintf(resetFlagsTxt, sizeof(resetFlagsTxt), "%02X/%04X/%02X", r0, r1, r2);
  if (r1 & 0x0003)       resetReason = RR_WDT;
  else if (r0 & 0x01)    resetReason = RR_POWER;
  else if (r0 & 0x0E)    resetReason = RR_BROWNOUT;
  else if (r1 & 0x0004)  resetReason = RR_SOFT;
  else if (!(r2 & 0x01)) resetReason = RR_POWER;
  else                   resetReason = RR_PIN;
  R_SYSTEM->RSTSR0 = 0;
  R_SYSTEM->RSTSR1 = 0;
  R_SYSTEM->RSTSR2 = 0x01;                   // als Warmstart markieren; nur ein Stromausfall setzt es zurueck
#endif
  if (resetReason != RR_WDT) lastHangStep = -1;
  if (lowmemMagic == LOWMEM_MAGIC && resetReason == RR_SOFT) resetReason = RR_LOWMEM;
  lowmemMagic = 0;
  EEPROM.get(EEPROM_ADDR_RESET, resetStats);
  if (resetStats.magic != RESET_MAGIC) resetStats = { RESET_MAGIC, 0, 0 };
  resetStats.boots++;
  if (resetReason == RR_WDT) resetStats.wdtResets++;
  EEPROM.put(EEPROM_ADDR_RESET, resetStats);
  setStep(STEP_SETUP);
}

// freier RAM zwischen Heap und Stack [Byte]
#if BC_HAS_WDT
extern "C" char* sbrk(int incr);
#endif
long freeRamBytes() {
#if BC_HAS_WDT
  char top;
  return (long)(&top - reinterpret_cast<char*>(sbrk(0)));
#else
  return -1;
#endif
}

void setup() {
  delay(250);
  Serial.begin(19200);
  // Board mit USB-Seriell (UNO R4): kurz warten, damit die Startmeldungen im Serial Monitor ankommen
  for (unsigned long t0 = millis(); !Serial && (millis() - t0) < SERIAL_WAIT_MS; ) delay(10);
  Serial.println(F("\nBattCtrl " BATTCTRL_VERSION " (" BATTCTRL_DATE ") startet"));
  readResetReason();
  Serial.print(F("Neustartgrund: ")); Serial.print(RR_TXT[resetReason]);
  Serial.print(F(" (")); Serial.print(resetFlagsTxt); Serial.print(F(")"));
  if (lastHangStep >= 0) { Serial.print(F(", hing in ")); Serial.print(STEP_TXT[lastHangStep]); }
  Serial.println();

  pinMode(BC_PIN_SD_CS, OUTPUT);   digitalWrite(BC_PIN_SD_CS, HIGH);    // SD-Karte abwaehlen
  // CAN-CS bleibt bis CAN.begin() auf LOW.  Das ist Absicht: Der MCP2515
  // ueberhoert dadurch den Reset-Befehl in CAN.begin().  Ein echter Reset schlaegt auf diesem Board
  // fehl (vermutlich wartet die Bibliothek danach zu kurz fuer ein Modul mit 8-MHz-Quarz).
  pinMode(BC_PIN_CAN_CS, OUTPUT);  digitalWrite(BC_PIN_CAN_CS, LOW);
  pinMode(BC_PIN_LED, OUTPUT);
  pinMode(BC_PIN_RELAY1, OUTPUT);
  pinMode(BC_PIN_RELAY2, OUTPUT);
  pinMode(BC_PIN_GRID_ON, INPUT);

  settingsLoad();
  adaptLoad();
  digitalWrite(BC_PIN_LED, LOW);

  // Vorgabewerte bis zu den ersten Sollwerten: Batterie auf 0 W halten (Modus 2 ohne Einspeiselimit).
  // So laedt oder entlaedt sie nach einem Neustart nicht, bis Home Assistant (oder nach 30 s der Rueckfall) vorgibt.
  sp.mode = 2; sp.targetW = 0; sp.maxSoc = CFG_MAX_SOC_DEFAULT; sp.marginW = PV(P_MARGIN); sp.balancerOn = false; sp.source = SP_INIT;
  cmd.maxSoc = CFG_MAX_SOC_DEFAULT;
  cmd.minSoc = sp.minSoc = (int)PV(P_MIN_SOC);
  cmd.marginW = PV(P_MARGIN);
  batt.soc = 50;
  grid.gridOn = true;

  Serial.println(F("Setup 1/6: Ethernet"));
  Ethernet.init(BC_PIN_ETH_CS);
  Ethernet.begin(mac, ip);
  if (Ethernet.hardwareStatus() == EthernetNoHardware) {
    while (true) { Serial.println(F("HALT: Ethernet shield was not found.")); delay(2000); }
  }
  Serial.print(F("server is at ")); Serial.println(Ethernet.localIP());

  Serial.println(F("Setup 2/6: UDP + Webserver"));
  udpShm.begin(multicastPort);
  udpShm.beginMulticast(multicastIP, multicastPort);
  server.begin();

  // CAN vor MQTT/FTP starten, damit der SBU auch ohne Netzwerkdienste versorgt wird
  Serial.println(F("Setup 3/6: CAN"));
  CAN.setPins(BC_PIN_CAN_CS);
  // Unveraendert uebernommen.  Die SMA-Doku nennt 500 kBit/s; bei einem MCP2515-Modul mit
  // 8-MHz-Quarz ergibt begin(1E6) in dieser Bibliothek tatsaechlich 500 kBit/s.
  bool canOk = false;
  for (uint8_t attempt = 0; attempt < 5 && !canOk; attempt++) {
    if (attempt > 0) {                      // Wiederholung: Ausgangslage wie oben herstellen
      Serial.println(F("CAN: Start fehlgeschlagen, neuer Versuch"));
      digitalWrite(BC_PIN_CAN_CS, HIGH); delay(20);
      digitalWrite(BC_PIN_CAN_CS, LOW);
      SPI.transfer(0x00);                   // Dummy-Byte, damit der folgende Reset-Befehl ueberhoert wird
      delay(1);
    }
    canOk = CAN.begin(CFG_CAN_BITRATE);
  }
  if (!canOk) {
    while (true) { Serial.println(F("HALT: Starting CAN failed!")); delay(2000); }
  }
  if (CAN_RX_BMS_ALARMS) CAN.filter(0x0300, 0x07A0);   // 0x300-0x31F und 0x340-0x35F: zusaetzlich 0x35A
  else                   CAN.filter(0x0307, 0xFFA8);   // nur 0x305, 0x306, 0x356

  // MQTT: ein Versuch, danach kuemmert sich mqttService() um die Verbindung
  Serial.println(F("Setup 4/6: MQTT"));
  mqttNet.setConnectionTimeout(NET_CONNECT_TIMEOUT_MS);
  ftpCmd.setConnectionTimeout(NET_CONNECT_TIMEOUT_MS);
  ftpData.setConnectionTimeout(NET_CONNECT_TIMEOUT_MS);
  mqttClient.setId(CFG_MQTT_CLIENT_ID);
  mqttClient.setUsernamePassword(MQTT_USER, MQTT_PASS);
  mqttClient.setConnectionTimeout(3000);
  mqttClient.onMessage(onMqttMessage);
  mqttConnect();
  canSendMeter(0);                                  // SBU waehrend des Starts mit 0 W versorgen

  Serial.println(F("Setup 5/6: NTP"));
  udpNtp.begin(NTP_LOCAL_PORT);
  setSyncProvider(getNtpTime);
  setSyncInterval(3600);
  canSendMeter(0);

  Serial.println(F("Setup 6/6: Zeitplan (FTP)"));
  scheduleLoad();
  scheduleEvaluate();
  canSendMeter(0);
  Serial.println(F("Setup fertig, Regelung laeuft"));
#if BC_HAS_WDT
  // Hardware-Watchdog: haengt die Hauptschleife laenger als 5 s, startet der Arduino neu
  if (WDT.begin(WDT_TIMEOUT_MS)) Serial.println(F("Watchdog aktiv (5 s)"));
  else Serial.println(F("Watchdog: Start fehlgeschlagen"));
#endif

  unsigned long nowMs = millis();
  bootMs = lastWatchdogMs = lastCtrlMs = lastMqttAttemptMs = nowMs;
  lastScheduleLoadMs = lastScheduleEvalMs = battGainCycleMs = lastStatusPrintMs = nowMs;
  lastLoopStartMs = loopWindowStartMs = lastFreshMs = nowMs;
  batt.lastIntegrateMs = nowMs;
}

void loop() {
  wdtRefresh();
  unsigned long nowMs = millis();

  // Laufzeitmessung: laengster Durchlauf je 10-s-Fenster
  unsigned long loopMs = nowMs - lastLoopStartMs;
  lastLoopStartMs = nowMs;
  if (loopMs > loopMaxCurMs) loopMaxCurMs = loopMs;
  if (elapsed(nowMs, loopWindowStartMs, 10000UL)) { loopWindowStartMs = nowMs; loopMaxMs = loopMaxCurMs; loopMaxCurMs = 0; }

  // Watchdog-Bit: toggelt nur, solange die Hauptschleife laeuft
  if (elapsed(nowMs, lastWatchdogMs, WATCHDOG_INTERVAL_MS)) {
    lastWatchdogMs = nowMs;
    watchdogBit = !watchdogBit;
  }

  setStep(STEP_CAN);     canReceive(nowMs);
  setStep(STEP_MQTT);    mqttService(nowMs);
  setStep(STEP_HTTP);    httpService(nowMs);
  setStep(STEP_FTP);     scheduleService(nowMs);
  wdtRefresh();

  // Regelschritt: bei neuen Netzdaten, sonst ersatzweise zeitgesteuert
  nowMs = millis();
  setStep(STEP_SHM);
  bool fresh = shmReceive(nowMs);
  if (fresh) {                                        // Regeltakt messen (gleitender Mittelwert)
    unsigned long dt = nowMs - lastFreshMs;
    lastFreshMs = nowMs;
    if (dt < 5000UL) shmIntervalMs = shmIntervalMs > 0 ? shmIntervalMs + 0.1 * ((double)dt - shmIntervalMs) : (double)dt;
  }
  bool tick = (fresh && elapsed(nowMs, lastCtrlMs, CTRL_MIN_INTERVAL_MS)) || elapsed(nowMs, lastCtrlMs, CTRL_FALLBACK_MS);
  setStep(STEP_CTRL);
  if (tick) {
    lastCtrlMs = nowMs;
    controlStep(nowMs);
  } else {
    gridUpdateValidity(nowMs);     // GridOn-Wechsel sofort melden
  }

  // Sicherheitsnetz gegen Speichermangel: lieber kontrolliert neu starten als unkontrolliert haengen
  static unsigned long memCheckMs = 0;
  if (elapsed(nowMs, memCheckMs, 10000UL)) {
    memCheckMs = nowMs;
    const long fr = freeRamBytes();
    if (fr >= 0 && fr < LOWMEM_RESTART_B) {
      Serial.print(F("Speicher knapp (")); Serial.print(fr); Serial.println(F(" B) - Neustart"));
      if (mqttClient.connected()) {
        mqttClient.beginMessage("HomeBattery/DiagVals/ResetReason");
        mqttClient.print("lowmem");
        mqttClient.endMessage();
      }
      canSendMeter(0);
      lowmemMagic = LOWMEM_MAGIC;
      delay(100);
#if BC_HAS_WDT
      NVIC_SystemReset();
#endif
    }
  }

  setStep(STEP_PUBLISH);
  publishAll(nowMs, tick);
  publishDiag(nowMs);
  publishStatus(nowMs);
  publishSaturation(nowMs);
  publishAdaptation(nowMs);

  if (STATUS_PRINT_MS && elapsed(nowMs, lastStatusPrintMs, STATUS_PRINT_MS)) {
    lastStatusPrintMs = nowMs;
    printStatus(nowMs);
  }
}
