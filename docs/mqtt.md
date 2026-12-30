# MQTT-Schnittstelle

Stand: BattCtrl 2.1.0 (2026-12-30)

Alle Topics beginnen mit `HomeBattery/`. Der Arduino sendet **ohne retain** und meldet sich mit der Client-ID `HomeBatteryArduino` (in `config.h` änderbar) beim Broker an.

**Sendetakt:** Jeder Wert geht sofort bei einer Änderung über sein Totband raus, höchstens einmal pro Sekunde. Ohne Änderung kommt er spätestens alle **10 s** (Lebenszeichen). In Home Assistant passt deshalb `expire_after: 30`.

**Vorzeichen auf einen Blick**

| Größe | Positiv bedeutet |
|---|---|
| `GridPower` | Netzbezug |
| `Power`, `Ampere` | Batterie entlädt |
| `DiagVals/Psbu`, `DiagVals/Pdiff` | der SBU „sieht Einspeisung“ und lädt mehr |
| `Status/SaturationSurplus` | Zusatzverbraucher dürfen mehr nehmen |

## Gesendete Topics

### Messwerte

Die Batteriewerte (`Voltage` bis `EnergyOut`, `SoC`, `Temperature`) kommen erst, nachdem der Arduino die CAN-Botschaft 0x305 des SBU einmal empfangen hat.

| Topic | Bedeutung | Einheit | Vorzeichen / Werte | Totband |
|---|---|---|---|---|
| `GridOn` | Rückmeldung Netzrelais (Eingang Pin 8) | – | `1` = Netz da, `0` = Inselbetrieb | jede Änderung |
| `GridPower` | Netzleistung laut SMA Sunny Home Manager 2.0 | W | + = Bezug, − = Einspeisung | 10 W |
| `Voltage` | Batteriespannung (SBU, 0x305) | V | – | 0,2 V |
| `Ampere` | Batteriestrom (SBU, 0x305) | A | + = Entladen, − = Laden | 1 A |
| `Power` | Batterieleistung | W | + = Entladen, − = Laden | 10 W |
| `PowerIn` | Ladeleistung | W | immer ≥ 0 | 10 W |
| `PowerOut` | Entladeleistung | W | immer ≥ 0 | 10 W |
| `EnergyIn` | geladene Energie seit dem Start des Arduino | kWh | steigend; nach einem Neustart wieder ab 0 (in HA `total_increasing`) | 0,01 kWh |
| `EnergyOut` | entladene Energie seit dem Start des Arduino | kWh | wie `EnergyIn` | 0,01 kWh |
| `Temperature` | Batterietemperatur (SBU, 0x305) | °C | – | 0,5 °C |
| `SoC` | Ladezustand (SBU, 0x305) | % | 0 … 100 | jede Änderung |

### Diagnose (`HomeBattery/DiagVals/…`)

| Topic | Bedeutung | Einheit | Werte |
|---|---|---|---|
| `Watchdog` | Lebenszeichen der Hauptschleife | – | `true`/`false`, wechselt alle 60 s |
| `Psbu` | an den SBU gesendete virtuelle Zählerleistung | W | + = SBU lädt mehr, − = SBU entlädt mehr; Totband 50 W |
| `Pdiff` | wirksame Regelabweichung | W | Vorzeichen wie `Psbu`; Totband 50 W |
| `AgeMsg305`, `AgeMsg356` | Alter der letzten CAN-Botschaft 0x305 (SBU) bzw. 0x356 (BMS) | s | – |
| `AgeShellyEM` | Alter des letzten Shelly-Werts | s | – |
| `AgeMqttPower`, `AgeMqttMode` | Alter von `target_power` bzw. `target_mode` | s | MQTT gilt nur bis 30 s |
| `AgeSHMmsg` | Alter des letzten Home-Manager-Datagramms | s | Netzdaten gelten nur bis 15 s |
| `CtrlMode` | wirksamer Modus | – | 0, 1, 2 (siehe unten) |
| `CtrlTargetPower` | wirksame Sollleistung | W | – |
| `CtrlSource` | wirksame Sollwertquelle | – | Code, siehe unten |
| `CtrlState` | Zustand des Reglers | – | Code, siehe unten |
| `CtrlMaxSoc`, `CtrlMinSoc` | wirksame SoC-Grenzen | % | – |
| `BattRejects` | verworfene Batteriewerte (Gegenprüfung SBU/BMS) seit dem Start | – | Zähler |
| `Version` | Firmware-Version | – | z. B. `2.1.0` |
| `Uptime` | Laufzeit seit dem Start | s | – |
| `ResetReason` | Grund des letzten Starts | – | `power-on`, `watchdog`, `software`, `lowmem`, `brown-out`, `reset-pin`, `unknown` |
| `ResetFlags` | Reset-Register RSTSR0/RSTSR1/RSTSR2 (hex) | – | zur Kontrolle von `ResetReason` |
| `HangStep` | nach einem Watchdog-Reset: Programmteil, in dem es hing | – | `can`, `mqtt`, `http`, `ftp`, `shm`, `control`, `publish`, `ntp`, `setup`; sonst `-` |
| `WdtResets` | Zahl der Watchdog-Resets | – | Zähler im EEPROM, bleibt über Neustarts erhalten |
| `Boots` | Zahl der Starts | – | Zähler im EEPROM |
| `FreeRam` | freier RAM zwischen Heap und Stack | Byte | unter 4000 B startet der Arduino gezielt neu (`lowmem`) |
| `LoopMax` | längster Durchlauf der Hauptschleife in den letzten 10 s | ms | – |

### Zustände (`HomeBattery/Status/…`)

Zustandswechsel gehen sofort raus, Leistungswerte bei einer Änderung ab 50 W (`SaturationSurplus` ab 25 W).

| Topic | Bedeutung | Einheit | Werte |
|---|---|---|---|
| `Problem` | Sammelstörung | – | `true` bei SBU-Zustand „Failure“ oder aktivem BMS-Alarm |
| `SbuState` | Betriebszustand des SBU (0x306) | – | `---`, `Operating`, `Warning`, `Failure` |
| `SbuError` | Fehlernummer des SBU (0x306) | – | `0` = kein Fehler |
| `BmsAlarms` | Alarme des BMS (0x35A) | – | JSON, z. B. `{"seen":1,"count":1,"bits":2,"list":["HighVoltage"]}` |
| `BmsWarnings` | Warnungen des BMS (0x35A) | – | JSON wie `BmsAlarms` |
| `ChargeVoltageLimit` | Ladeschlussspannung laut BMS (0x351) | V | nur solange 0x351 kommt |
| `ChargeCurrentLimit` | Ladestromgrenze laut BMS (0x351) | A | nur solange 0x351 kommt |
| `ChargePowerLimit` | Ladestromgrenze × Batteriespannung | W | nur solange 0x351 kommt |
| `DischargeCurrentLimit` | Entladestromgrenze laut BMS (0x351) | A | nur solange 0x351 kommt |
| `DischargeVoltageLimit` | Entladeschlussspannung laut BMS (0x351) | V | nur solange 0x351 kommt |
| `SaturationState` | Sättigungszustand der Batterie | – | `none`, `charge`, `discharge`, `full`, `empty` (siehe unten) |
| `SaturationProbe` | Prüfphase läuft | – | `true`/`false` |
| `SaturationPower` | Leistung, bei der die Batterie gerade hängt | W | ohne Vorzeichen |
| `SaturationLimit` | erkannte Leistungsgrenze (Plateau) | W | nur bei `charge`/`discharge`, sonst 0 |
| `SaturationUnmet` | Regelabweichung, die die Batterie nicht ausgleichen kann | W | ohne Vorzeichen, 0 ohne Sättigung |
| `SaturationSurplus` | Stellgröße für Zusatzverbraucher | W | + = dürfen mehr nehmen, − = müssen zurücknehmen; 0 bei `none` |
| `SocAdaptation` | SoC-Adaption läuft | – | `idle`, `active` |
| `SocAdaptationAgeDays` | Tage seit der letzten abgeschlossenen Adaption | d | `0` = heute oder unbekannt |

## Empfangene Topics (`HomeBattery/MqttRemoteControl/…`)

Werte als Text, Zahlen mit Punkt als Dezimaltrennzeichen. „Wahr“ ist `true`, `on` oder `1`.

| Topic | Werte / Bereich | Bedeutung | Ohne frischen Wert |
|---|---|---|---|
| `target_mode` | `0`, `1`, `2` (andere werden ignoriert) | Betriebsart, siehe unten | muss mindestens alle **30 s** kommen |
| `target_power` | −5000 … 5000 W (wird begrenzt) | Sollleistung, Bedeutung je Modus | muss mindestens alle **30 s** kommen |
| `max_soc` | 0 … 100 % | über diesem SoC wird nicht mehr geladen | letzter Wert bleibt; Startwert 85 % |
| `min_soc` | 0 … 90 % (0 = aus) | unter diesem SoC wird nicht mehr entladen | letzter Wert bleibt; Startwert = Parameter „Min SoC ohne MQTT“ |
| `grid_power_margin` | W, + = leichter Bezug | Nullpunkt-Regellage am Netzanschluss | letzter Wert bleibt; Startwert = Parameter `mg` (40 W) |
| `pv_surplus` | W | PV-Überschuss laut HA. In Modus 1 regelt der Arduino nur dann auf die Regellage, wenn `pv_surplus` > `grid_power_margin`, sonst auf 0 W Netz | letzter Wert bleibt |
| `balancer_on` | wahr / falsch | schaltet die Balancer-Relais (Pin 6 und 7) | letzter Wert bleibt |
| `soc_adaptation` | `start` (oder wahr) / `stop` (oder `false`, `off`, `0`) | SoC-Adaption starten bzw. abbrechen | gespeicherte (retained) Nachrichten werden ignoriert |
| `debug` | wahr / falsch | Regelgrößen bei jedem Regelschritt senden | – |
| `use_shelly` | wahr / falsch | Shelly-Messung als Ersatz zulassen | – |

Zusätzlich abonniert der Arduino das Leistungs-Topic eines Shelly EM, der die AC-Leistung des SBU misst (`config.h`: `CFG_TOPIC_SHELLY`, z. B. `shellies/shellyem-<ID>/emeter/0/power`). Erwartet wird W mit + = Entladen. Der Wert wirkt 5 s lang (Parameter `sw`) und nur, solange kein frischer CAN-Wert vorliegt.

**Gültigkeit der Sollwerte:** MQTT gilt als Sollwertquelle nur, solange `target_mode` **und** `target_power` jeweils jünger als 30 s sind. `max_soc`, `min_soc`, `grid_power_margin` und `balancer_on` wirken nur, solange MQTT die wirksame Quelle ist. Ist MQTT veraltet, gilt in der Betriebsart „Auto“ die Zeitplan-Datei und, wenn auch die nichts vorgibt, die Handwerte (Modus 1, 0 W, Max SoC 85 %, Balancer an). Nach einem Start hält der Arduino die Batterie bis zu 30 s auf 0 W und wartet auf MQTT.

Tipp: `target_mode` und `target_power` mit retain senden. Dann hat der Arduino nach einem Neustart sofort gültige Sollwerte.

## Betriebsarten (`target_mode`)

| Modus | Name | `target_power` |
|---|---|---|
| 0 | Eigenverbrauch (Nulleinspeisung) | `0`: Netz auf die Regellage regeln, Batterie lädt und entlädt frei, wie mit der Original-Meter-Box. `> 0`: mindestens mit dieser Leistung laden, notfalls aus dem Netz; PV-Überschuss darüber wird zusätzlich geladen. `< 0`: Entladen auf höchstens diesen Betrag begrenzen |
| 1 | SoC halten | wird ignoriert. Kein Entladen, Laden nur aus PV-Überschuss |
| 2 | Überschuss ins Netz, Batterie ruht | `0`: Batterie auf 0 W. `> 0`: Einspeisebegrenzung, was darüber liegt, wird geladen |

Für alle Modi gilt:
- Ab SoC ≥ `max_soc` wird nicht mehr geladen, bis der SoC um die SoC-Hysterese (Parameter `hy`, 2 %) gefallen ist. In Modus 0 mit `target_power` = 0 darf die Batterie dann weiter ins Haus entladen.
- Ab SoC ≤ `min_soc` wird nicht mehr entladen, ebenfalls mit Hysterese.
- Eine laufende SoC-Adaption übersteuert jede Vorgabe.

## Codes

**`CtrlSource`** (wirksame Sollwertquelle)

| Code | Quelle |
|---|---|
| 0 | Start, wartet auf MQTT (Batterie auf 0 W) |
| 1 | Handwerte (Weboberfläche) |
| 2 | Zeitplan-Datei (FTP) |
| 3 | MQTT |
| 4 | SoC-Adaption |

**`CtrlState`** (Zustand des Reglers)

| Code | Zustand |
|---|---|
| 0 | Inselbetrieb (Netz aus), Psbu = 0 |
| 1 | Eigenverbrauch |
| 2 | Eigenverbrauch, SoC-Grenze erreicht |
| 3 | Laden mit Mindestleistung |
| 4 | Eigenverbrauch, Entladen begrenzt |
| 5 | Laden nur aus PV-Überschuss |
| 6 | Batterie halten |
| 7 | Einspeisebegrenzung |
| 8 | Keine Netzdaten, Batterie auf 0 W |
| 9 | Keine Batteriedaten |
| 10 | Eigenverbrauch, Min SoC erreicht (kein Entladen) |

**`SaturationState`**

| Wert | Bedeutung |
|---|---|
| `none` | keine Sättigung, `SaturationSurplus` = 0 |
| `charge` | Batterie nimmt nicht mehr auf, obwohl Überschuss da ist (Lade-Leistungsgrenze). `SaturationLimit` ist die erkannte Grenze |
| `discharge` | Batterie gibt nicht mehr ab, obwohl Bezug da ist (Entlade-Leistungsgrenze) |
| `full` | SoC ≥ Max SoC, Laden gesperrt. Überschuss steht vollständig für Verbraucher zur Verfügung |
| `empty` | SoC ≤ Min SoC, Entladen gesperrt |
