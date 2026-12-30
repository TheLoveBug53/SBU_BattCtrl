# Hardware

Stand: BattCtrl 2.1.0 (2026-12-30)

BattCtrl ersetzt die SMA **Meter Box für Sunny Backup**. Die Original-Meter-Box liest den Stromzähler aus und meldet dem Sunny Backup (SBU 5000) per CAN die Netzleistung, die der SBU auf null regelt. BattCtrl liefert dem SBU stattdessen eine berechnete, „virtuelle“ Zählerleistung und kann ihm damit eine Strategie vorgeben: Eigenverbrauch, SoC halten, Laden mit fester Leistung usw.

## Komponenten

| Komponente | Typ | Bemerkung |
|---|---|---|
| Mikrocontroller | Arduino UNO R4 Minima (Renesas RA4M1, 32 KB RAM, 256 KB Flash) | Hardware-Watchdog wird genutzt |
| Netzwerk | Ethernet-Shield mit WIZnet-Chip (W5100 oder W5500, die Bibliothek erkennt den Typ selbst) | LAN mit fester IP, kein WLAN, kein DHCP. CS an Pin 10, SD-Karte des Shields an Pin 4 (wird nur abgewählt) |
| CAN | MCP2515-Modul **HW-184** mit Transceiver TJA1050 und **8-MHz-Quarz** | SPI, CS an Pin 9. 500 kBit/s (siehe Hinweis zum Quarz). Andere MCP2515-Module gehen auch |
| Netzleistung | **SMA Sunny Home Manager 2.0**, Speedwire-Multicast 239.12.255.254:9522 | **Sendeintervall im Home Manager auf 200 ms herabsetzen** (siehe unten). Gefiltert wird auf die Seriennummer in `secrets.h` |
| Batteriemessung, Ersatz | Shelly EM (optional), misst die AC-Leistung des SBU | nur Ersatz, wenn keine frischen CAN-Werte da sind. Kommt per MQTT |
| Netzrückmeldung | Multifunktionsrelais des SBU 5000, auf „Netz vorhanden“ (Public Grid) eingestellt | Eingang Pin 8, Pull-up-Widerstand im Kabel |
| Balancer | 2 Relais, je eines pro Batteriepack | Ausgänge Pin 6 und 7, werden immer gemeinsam geschaltet. Setzt einen Umbau der Packs voraus, siehe [Balancer-Steuerung](#balancer-steuerung) |
| Stromversorgung | 5-V-USB-Netzteil an der USB-C-Buchse, **am unterbrechungsfreien Ausgang des Backup-Systems** | alternativ 6–24 V an VIN möglich. Ebenso Netzwerk-Switch, MQTT-Broker und Home Assistant, siehe unten |

Batteriekapazität und Zellzahl braucht BattCtrl nicht. SoC, Spannung, Strom und Temperatur liefert der SBU fertig per CAN.

### Referenzanlage

Entwickelt und im Dauerbetrieb an:

| | |
|---|---|
| Wechselrichter | SMA Sunny Backup SBU 5000 |
| Batterie | 2 × **Gobelpower GP-SR1-PC200** (LiFePO4), parallel, zusammen rund 30 kWh |
| BMS | **Pace-BMS** in jedem Pack, CAN im SMA-Protokoll (0x351, 0x355, 0x356, 0x35A) |
| Netzleistung | SMA Sunny Home Manager 2.0, Sendeintervall 200 ms |

Wichtig: In den Einstellungen des Home Managers das Sendeintervall der Messwerte auf **200 ms** herabsetzen (Werkseinstellung 1 s). Sonst regelt BattCtrl spürbar träger.

### Balancer-Steuerung

Die Gobelpower-Packs haben neben dem Balancing im BMS einen **Zusatz-Balancer**. Ab Werk läuft er **dauerhaft** und ist von außen nicht schaltbar. Dann gleicht er die Zellen auch in Teilladung ab, wo die Zellspannungen von LiFePO4 kaum etwas über den Ladezustand aussagen. Die Zellen können sich dadurch eher vertrimmen als angleichen.

Freigegeben wird der Zusatz-Balancer über einen Enable-Eingang, der ab Werk per **Lötbrücke** fest auf „an“ liegt. In der Referenzanlage ist diese Brücke in jedem Pack entfernt und der Enable-Eingang über einen **potentialfreien Kontakt nach außen** geführt. Eine eigene Versorgung ist nicht nötig. BattCtrl schaltet diesen Kontakt über die Relais an Pin 6 und 7. So wird ein gezieltes **Top-Balancing** möglich: Der Balancer arbeitet nur, wenn es sinnvoll ist, etwa während einer SoC-Adaption (Vollladung), und bleibt in Teilladung aus. Home Assistant steuert das über `balancer_on` (siehe [MQTT](mqtt.md)); ohne Vorgabe sind die Balancer an (Handwert).

> ⚠️ Der Umbau (Lötbrücke entfernen, Enable herausführen) erfordert das Öffnen der Batteriepacks. Das kann die Herstellergarantie beenden und darf nur mit entsprechender Sachkunde erfolgen (hohe Ströme, Kurzschlussgefahr). Ohne Umbau bleiben die Relaisausgänge einfach unbeschaltet; BattCtrl funktioniert sonst unverändert.

Andere Batterien mit SMA-kompatiblem CAN-BMS sollten ebenso funktionieren, da BattCtrl nur die Standardbotschaften mitliest. Rückmeldungen zu anderen Batterien sind willkommen.

## Stromversorgung

Der Arduino gehört wie Home Assistant, MQTT-Broker, Router/Switch und der Sunny Home Manager an die **unterbrechungsfreie (Backup-)Phase** des Sunny Backup. Dann laufen Steuerung und Kommunikation bei einem Netzausfall weiter, und BattCtrl erkennt über den Eingang „Netz vorhanden“ den Inselbetrieb, statt selbst auszufallen. Nach Netzrückkehr muss so nichts neu starten.

## Grundeinstellungen von SBU und Batterie

BattCtrl setzt eine **fertig in Betrieb genommene Anlage** voraus. Zwingend für BattCtrl sind:

- **Firmware:** Im SBU 5000 muss die aktuelle **US-Firmware des Sunny Island 5048U** laufen, **mindestens Version 7.304**.
- **Betriebsart:** Der SBU muss auf **Eigenverbrauch (SelfConsumption)** konfiguriert sein. Nur dann regelt er auf die Zählerleistung, die BattCtrl ihm meldet.

Die übrigen Grundeinstellungen im Sunny Backup SBU 5000 (u. a. Batterietyp und Lithium-Betrieb mit externem BMS, CAN-Kommunikation, Multifunktionsrelais auf „Netz vorhanden“) und in den Batteriepacks bzw. ihrem BMS (u. a. CAN-Protokoll für SMA, Adressierung bei Parallelbetrieb, Lade- und Entladegrenzen) sind **nicht Teil dieses Projekts**. Maßgeblich sind die Dokumentationen von SMA und des Batterieherstellers.

## Einbindung zwischen BMS und SBU 5000

BattCtrl sitzt **nicht zwischen** BMS und SBU und verändert keine Botschaften. Es ist ein **zusätzlicher Teilnehmer am bestehenden CAN-Bus** zwischen SBU und BMS, dort wo sonst die Meter Box hängt. Die Botschaften des BMS an den SBU (0x351, 0x355, 0x356, 0x35A …) gehen unverändert direkt zum SBU. Die Batterieschutzgrenzen des BMS wirken deshalb immer, auch wenn BattCtrl ausfällt.

| CAN-ID | Richtung | Sender | Inhalt | Verwendung in BattCtrl |
|---|---|---|---|---|
| 0x305 | gelesen | SBU | Batteriespannung, -strom, -temperatur, SoC | Hauptquelle für Batterieleistung und SoC; MQTT `Voltage`, `Ampere`, `Power`, `SoC`, `Temperature` |
| 0x306 | gelesen | SBU | SOH, Betriebszustand, Fehlernummer | MQTT `SbuState`, `SbuError`, `Problem` |
| 0x351 | gelesen | BMS | Ladeschlussspannung, Lade- und Entladestromgrenze, Entladeschlussspannung | MQTT `Charge…Limit`; bekannte Grenze für die Sättigungserkennung |
| 0x356 | gelesen | BMS | Spannung, Strom, Temperatur | zweite Batteriemessung, Gegenprüfung (Parameter `bq`, `pw`) |
| 0x35A | gelesen | BMS | Alarme und Warnungen | MQTT `BmsAlarms`, `BmsWarnings`, `Problem` |
| 0x410 | **gesendet** | BattCtrl | virtuelle Zählerleistung (Betrag + Richtung Bezug/Einspeisung) | das ist die Stellgröße für den SBU |
| 0x411 | **gesendet** | BattCtrl | PV-Energie | immer 0 |
| 0x412 | **gesendet** | BattCtrl | Zählerstände Bezug und Einspeisung (kWh) | vom Home Manager durchgereicht |

Gesendet wird höchstens alle 150 ms, normal einmal je Home-Manager-Datagramm (200 ms), ohne Datagramm spätestens alle 1,5 s. Der CAN-Filter lässt 0x300–0x31F und 0x340–0x35F durch (`config.h`: `CFG_CAN_RX_BMS_ALARMS`).

**Hinweis zum Quarz:** Die Bibliothek „CAN“ geht von einem 16-MHz-Quarz aus. Bei einem MCP2515-Modul mit 8-MHz-Quarz ergibt `CAN.begin(1E6)` deshalb die 500 kBit/s, die SMA vorgibt. Bei einem Modul mit 16 MHz in `config.h` `CFG_CAN_BITRATE 500E3` eintragen.

## Verdrahtung

| Arduino-Pin | Signal | Gegenstelle |
|---|---|---|
| D13 / D12 / D11 (SPI SCK / MISO / MOSI) | SPI | Ethernet-Shield (über ICSP bzw. Shield-Stecker) und MCP2515-Modul |
| D10 | CS Ethernet | Ethernet-Shield |
| D9 | CS CAN | MCP2515-Modul |
| D4 | CS SD-Karte | Ethernet-Shield (nur abgewählt, HIGH) |
| D5 | Status-LED | LED mit Vorwiderstand, auf der Weboberfläche schaltbar |
| D6 | Balancer-Relais 1 (Batteriepack 1) | Relais, an = HIGH |
| D7 | Balancer-Relais 2 (Batteriepack 2) | Relais, an = HIGH |
| D8 | Netz vorhanden | Multifunktionsrelais des SBU (Public Grid): HIGH = Netz da, LOW = Inselbetrieb. Der Eingang hat keinen internen Pull-up; der Pull-up-Widerstand sitzt im Kabel |
| 5 V / GND | Versorgung | MCP2515-Modul, Relaismodul |
| MCP2515 CAN_H / CAN_L / GND | CAN-Bus | Bus SBU ↔ BMS |
| MCP2515 INT | – | nicht verwendet (der Sketch fragt ab) |

**CAN-Kabel:** Der Arduino wird mit einem umgebauten Netzwerkkabel (RJ45) in die bestehende CAN-Verbindung zwischen SBU und BMS **eingeschleift**, liegt also in der Mitte des Busses. SMA verwendet RJ45; laut SMA-Doku zur Batterieanbindung (Sunny Island, gleiches Protokoll) liegt CAN_H auf Pin 4, CAN_L auf Pin 5 und CAN_GND auf Pin 2. Bitte am eigenen SBU bzw. BMS prüfen.

**Terminierung:** Ein CAN-Bus braucht an **beiden Enden** je 120 Ω zwischen CAN_H und CAN_L, zusammen also etwa 60 Ω. Sitzt der Arduino in der Mitte, gehört auf seinem Modul **kein** Abschluss: Beim HW-184 den Jumper **J1 abziehen**. Mit gestecktem J1 hat der Bus drei Abschlüsse (etwa 40 Ω). Das funktioniert bei kurzen Leitungen oft trotzdem, liegt aber außerhalb der Norm. Prüfen: Anlage aus, mit dem Multimeter zwischen CAN_H und CAN_L messen. Etwa 60 Ω mit abgezogenem J1 sind richtig. Misst man ohne J1 etwa 120 Ω, fehlt an einem Ende ein Abschluss; dann J1 stecken lassen oder das Busende nachrüsten.

**Spannungspegel:** Der UNO R4 Minima arbeitet mit 5-V-Logik. MCP2515-Module mit TJA1050 brauchen 5 V und passen damit direkt.

## Verhalten bei Ausfällen und Rückfallebenen

| Ausfall | Erkennung | Verhalten |
|---|---|---|
| Arduino hängt | Hardware-Watchdog (5 s) | Neustart nach etwa 5 s, danach Batterie auf 0 W, bis Sollwerte kommen. `ResetReason` = `watchdog`, `HangStep` zeigt, wo es hing |
| Arduino zu wenig Speicher | `FreeRam` < 4000 B | gezielter Neustart, `ResetReason` = `lowmem` |
| Arduino ohne Strom oder dauerhaft gestört | im SBU: keine 0x410 mehr; in HA: Sensoren laufen per `expire_after` ab, `Watchdog` wechselt nicht mehr | Der SBU verhält sich neutral: nur noch Backup-Betrieb, kein Eigenverbrauch (getestet). Die Batterie wird weder geladen noch entladen, bei Netzausfall versorgt der SBU das Haus weiter. Als zweite Stufe kann HA den Arduino über eine schaltbare Steckdose neu starten |
| Home Manager oder Netzwerk weg | kein Datagramm seit 15 s | Zustand „Keine Netzdaten“: Batterie wird auf 0 W gehalten |
| Home Assistant oder MQTT weg | `target_mode`/`target_power` älter als 30 s | Zeitplan-Datei, sonst Handwerte (Vorgabe: Modus 1 = SoC halten, kein Entladen). Neuverbindung zum Broker alle 15 s |
| CAN-Botschaft 0x305 fehlt | älter als „Wirkfenster“ (Parameter `cw`, 3,1 s) | Ersatz durch 0x356 bzw. Shelly EM. Ohne Batteriemessung nur reiner Eigenverbrauch (Modus 0) oder Psbu = 0 |
| Kurze Fehlwerte des BMS | Gegenprüfung 0x305 ↔ 0x356 | Ausreißer über 1500 W Abweichung werden verworfen (`BattRejects`) |
| Netzausfall (Inselbetrieb) | Pin 8 LOW | Psbu = 0, der SBU versorgt das Haus selbst |
| FTP-Server weg | Verbindungsfehler | bisheriger Zeitplan bleibt gültig |
| Batterie außerhalb ihrer Grenzen | BMS (0x351, 0x35A) | wirkt direkt im SBU, unabhängig von BattCtrl |

**Sicherheitshinweise**
- BattCtrl greift nur über die virtuelle Zählerleistung in die Regelung des SBU ein. Schutzfunktionen von BMS und SBU bleiben vollständig aktiv. Sie dürfen nicht durch Einstellungen am SBU umgangen werden, damit BattCtrl „mehr“ kann.
- Arbeiten an der AC-Seite (Netzrückmeldung, Shelly EM, Relais) nur durch eine Elektrofachkraft.
- Den CAN-Bus nur im ausgeschalteten Zustand verbinden. Falsch verdrahtete CAN_H/CAN_L oder eine fehlende Terminierung können die Kommunikation zwischen BMS und SBU stören, und der SBU geht dann in Störung.
- Nach dem Aufspielen einer neuen Firmware die ersten Minuten beobachten (Weboberfläche oder Serial Monitor).
