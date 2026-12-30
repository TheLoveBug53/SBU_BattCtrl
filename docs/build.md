# Firmware bauen und aufspielen

Stand: BattCtrl 2.1.0 (2026-12-30)

## Board

| | |
|---|---|
| Board | Arduino UNO R4 Minima |
| Board-Paket | „Arduino UNO R4 Boards“ (`arduino:renesas_uno`), im Boardverwalter der Arduino IDE |
| IDE | Arduino IDE 2.x |

`WDT.h` (Hardware-Watchdog), `EEPROM.h` und `SPI.h` gehören zum Board-Paket. Beim Kompilieren meldet die IDE, die WDT-Bibliothek sei „möglicherweise inkompatibel“. Diese Warnung ist harmlos.

## Bibliotheken

Alle über den Bibliotheksverwalter der Arduino IDE installierbar:

| Bibliothek | Autor | Header | Zweck |
|---|---|---|---|
| Ethernet | Arduino | `Ethernet.h`, `EthernetUdp.h` | LAN, Webserver, Speedwire-Multicast, NTP, FTP |
| ArduinoMqttClient | Arduino | `ArduinoMqttClient.h` | MQTT |
| CAN | Sandeep Mistry | `CAN.h` | MCP2515 |
| Time | Michael Margolis / Paul Stoffregen | `TimeLib.h` | Uhrzeit für Zeitplan und SoC-Adaption |

Die Bibliothek **ArduinoFTPClient wird nicht mehr gebraucht**. Seit Version 2.1 enthält der Sketch einen eigenen kleinen FTP-Client ohne dynamischen Speicher; die Bibliothek verlor bei jedem Abruf Speicher. Anpassungen an Bibliotheken sind nicht nötig.

### Getestete Versionen

Fehlerfrei kompiliert mit Arduino IDE 2.x am 30.12.2026: Programmspeicher 136.776 Byte (52 %), globale Variablen 14.312 Byte (43 % des RAM).

| Komponente | Version |
|---|---|
| Board-Paket Arduino UNO R4 Boards (`arduino:renesas_uno`) | 1.5.3 |
| Ethernet | 2.0.2 |
| ArduinoMqttClient | 0.1.8 |
| CAN (Sandeep Mistry) | 0.3.1 |
| Time | 1.6.1 |

Aus dem Board-Paket kommen zusätzlich SPI, EEPROM 1.0, WDT 0.0.1 sowie BlockDevices und Storage.

## Dateien

Alle Dateien liegen im Sketch-Ordner `firmware/SBU_BattCtrl/`. Die Arduino IDE verlangt, dass der Ordner so heißt wie die `.ino`-Datei.


| Datei | Inhalt | ins Repo? |
|---|---|---|
| `SBU_BattCtrl.ino` | Programm | ja |
| `config.h` | Anlagenkonfiguration: Pins, Leistungsgrenzen, Shelly-Topic, Zeitplanpfad, NTP | ja |
| `secrets.example.h` | Vorlage für Zugangsdaten | ja |
| `secrets.h` | eigene Zugangsdaten und Adressen | **nein** (`.gitignore`) |
| `BattCtrlPage.h` | Weboberfläche (HTML/CSS/JS) | ja |
| `BatCtrl.example.txt` | Beispiel für die Zeitplan-Datei (liegt auf dem FTP-Server) | ja |

## Erstes Aufspielen

1. Board-Paket und Bibliotheken installieren.
2. `secrets.example.h` nach `secrets.h` kopieren und ausfüllen: MAC, IP, Seriennummer des Home Managers, MQTT-Broker, optional FTP.
3. In `config.h` mindestens das Shelly-Topic (oder `CFG_USE_SHELLY_DEFAULT false`) und, falls abweichend, Pins und Wechselrichter-Grenze anpassen.
4. Im SMA Sunny Home Manager 2.0 das **Sendeintervall auf 200 ms herabsetzen** (Werkseinstellung 1 s). Sonst regelt BattCtrl spürbar träger.
5. Kompilieren und hochladen. Im Serial Monitor (19200 Baud) erscheinen die Schritte „Setup 1/6“ bis „Setup fertig, Regelung laeuft“ und „Watchdog aktiv (5 s)“.
6. Weboberfläche unter `http://<IP>/` öffnen und Werte prüfen.

## Spätere Updates

Läuft schon eine Version mit Watchdog, findet die IDE das Board nach dem automatischen Reset manchmal nicht wieder („Lost device after RESET? … exit status 74“). Dann:

1. Reset-Taste am Board zweimal schnell drücken, bis die LED „L“ langsam pulsiert. Das Board wartet jetzt im Bootloader.
2. Unter „Werkzeuge → Port“ prüfen, ob der Port noch stimmt.
3. „Hochladen“ klicken.

Gespeicherte Einstellungen im EEPROM bleiben bei einem Update erhalten. Neue Parameter starten mit ihrer Vorgabe.
