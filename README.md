# SBU_BattCtrl – Arduino-Batteriecontroller für SMA Sunny Backup SBU 5000

> **English summary:** SBU_BattCtrl replaces the SMA *Meter Box for Sunny Backup* with an
> Arduino UNO R4. It sends a calculated "virtual" grid power to the SBU 5000 via CAN and thereby
> controls charging and discharging: zero feed-in, hold SoC, charge with fixed power, feed-in limit.
> Grid power comes from the SMA Sunny Home Manager 2.0 (send interval set to 200 ms); everything is integrated into Home Assistant via MQTT,
> including saturation detection, SoC calibration, BMS limits and diagnostics.
> Documentation is in German.

**Status:** Die Vorgängerversionen laufen im Dauerbetrieb an der Anlage des Autors
(SBU 5000, 2 × Gobelpower GP-SR1-PC200 mit Pace-BMS, rund 30 kWh, Home Assistant mit Preissteuerung).
Version 2.1.0 ist eine aufgeräumte Fassung für die Veröffentlichung ohne funktionale
Änderungen; sie kompiliert fehlerfrei, der Feldtest steht noch aus.

SBU_BattCtrl ersetzt die SMA **Meter Box für Sunny Backup** durch einen Arduino.
Statt der echten Netzleistung meldet er dem Sunny Backup (SBU 5000) eine berechnete,
„virtuelle“ Zählerleistung und gibt ihm damit eine Strategie vor: Eigenverbrauch
(Nulleinspeisung), SoC halten, Laden mit fester Leistung, Einspeisebegrenzung.
Per **MQTT** ist er vollständig in **Home Assistant** eingebunden.

So wird aus einer älteren Backup-Anlage ein steuerbarer Hausspeicher, zum Beispiel
mit Preissteuerung nach dynamischem Stromtarif.

![Weboberfläche](docs/weboberflaeche.png)

> ⚠️ **Sicherheitshinweis:** Das Projekt greift in die Regelung eines
> Batterie-Wechselrichters ein. Aufbau und Betrieb erfolgen auf eigene Verantwortung.
> Arbeiten an netzgekoppelten Anlagen nur durch Elektrofachkräfte.
> Die Software wird ohne Gewährleistung bereitgestellt (siehe [LICENSE](LICENSE)).

## Funktionen

- **Betriebsarten** von Home Assistant, Zeitplan-Datei oder Weboberfläche:
  Eigenverbrauch, SoC halten, Batterie ruhen lassen / Einspeisebegrenzung,
  Laden mit Mindestleistung
- **Min-/Max-SoC** mit Hysterese
- **Sättigungserkennung**: meldet, wenn die Batterie an ihrer Lade- oder
  Entladegrenze hängt, und stellt den nicht aufnehmbaren Überschuss als Stellgröße
  bereit – für Wallbox, Heizstab oder einen Zweitspeicher
- **SoC-Adaption**: Vollladung zur Kalibrierung, mit Altersanzeige
- **SBU- und BMS-Daten** über CAN: SoC, Spannung, Strom, Temperatur,
  Lade-/Entladegrenzen, Alarme und Warnungen
- **Weboberfläche** mit Live-Verlauf, Messwerten und allen Regelparametern
- **Robust**: Hardware-Watchdog, Reset-Diagnose, freier RAM, Fallback auf
  Zeitplan bzw. Handwerte, wenn Home Assistant schweigt
- **Netzausfallerkennung** über das Multifunktionsrelais des SBU

## Aufbau des Repositorys

| Ordner | Inhalt |
|---|---|
| [`firmware/SBU_BattCtrl/`](firmware/SBU_BattCtrl/) | Arduino-Sketch |
| [`homeassistant/packages/`](homeassistant/packages/) | HA-Package: alle MQTT-Entitäten, Helfer, Sollwert-Senden, Watchdog |
| [`homeassistant/dashboard/`](homeassistant/dashboard/) | Beispielkarten |
| [`docs/`](docs/) | Dokumentation |

## Dokumentation

| Dokument | Inhalt |
|---|---|
| [Hardware](docs/hardware.md) | Komponenten, Verdrahtung, CAN, Verhalten ohne Arduino |
| [Firmware bauen](docs/build.md) | Board-Paket, Bibliotheken, Konfiguration, Aufspielen |
| [Funktionsweise](docs/funktionsweise.md) | Regelprinzip, Sättigung, SoC-Adaption, Watchdog |
| [MQTT-Schnittstelle](docs/mqtt.md) | alle Topics, Betriebsarten, Codes |
| [Parameter](docs/parameter.md) | Regelparameter der Weboberfläche |

## Schnellstart

1. **Hardware** aufbauen → [docs/hardware.md](docs/hardware.md)
2. **Firmware**: `secrets.example.h` nach `secrets.h` kopieren und ausfüllen,
   `config.h` an die Anlage anpassen, kompilieren und flashen → [docs/build.md](docs/build.md)
3. **Home Assistant**: Packages aktivieren (`configuration.yaml`):
   ```yaml
   homeassistant:
     packages: !include_dir_named packages
   ```
4. [`battctrl.yaml`](homeassistant/packages/battctrl.yaml) nach `/config/packages/`
   kopieren und HA neu starten. Alle Entitäten erscheinen unter dem Gerät **BattCtrl**.
5. Den Modus über `input_number.battery_target_mode_calculated` und
   `input_number.battery_target_power_calculated` vorgeben – von Hand oder aus eigenen
   Automationen. Das Package sendet beides alle 10 s an den Arduino.

## Voraussetzungen

- SMA Sunny Backup SBU 5000 mit **US-Firmware des Sunny Island 5048U ab Version 7.304**, konfiguriert auf **Eigenverbrauch (SelfConsumption)**
- Lithium-Batterie mit BMS am CAN-Bus
- **SMA Sunny Home Manager 2.0** als Quelle der Netzleistung (Speedwire), Sendeintervall auf **200 ms** herabgesetzt
- Arduino UNO R4 Minima, Ethernet-Shield (W5100/W5500), MCP2515-CAN-Modul
- MQTT-Broker (z. B. Mosquitto-Add-on) und Home Assistant mit MQTT-Integration
- Eine nach Herstellerangaben in Betrieb genommene Anlage: Grundeinstellungen in SBU 5000 und Batterie-BMS gemäß Doku von SMA bzw. Batteriehersteller ([Details](docs/hardware.md#grundeinstellungen-von-sbu-und-batterie))
- Versorgung von Arduino, Netzwerk und Home Assistant über die **unterbrechungsfreie Phase** des Backup-Systems

## Lizenz

MIT – siehe [LICENSE](LICENSE).

*SMA, Sunny Backup und Sunny Home Manager sind Marken der SMA Solar Technology AG.
Dieses Projekt steht in keiner Verbindung zu SMA.*
