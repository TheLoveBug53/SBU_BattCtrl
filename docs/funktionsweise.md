# Funktionsweise

Stand: BattCtrl 2.1.0 (2026-12-30)

## Regelprinzip

Der Sunny Backup (SBU 5000) regelt die Leistung, die ihm die Meter Box als Netzleistung meldet, auf null: Meldet sie Einspeisung, lädt er mehr. Meldet sie Bezug, entlädt er mehr oder lädt weniger. BattCtrl nutzt genau diesen Mechanismus. Statt der echten Netzleistung sendet es eine berechnete Größe **Psbu** (CAN 0x410). Damit gibt es dem SBU vor, wie viel er laden oder entladen soll.

Ablauf je Regelschritt, normal alle 200 ms:

1. **Netzleistung** vom SMA Sunny Home Manager 2.0 lesen (Speedwire-Multicast, Sendeintervall 200 ms).
2. **Batterieleistung** vom SBU lesen (CAN 0x305), ersatzweise vom BMS (0x356) oder vom Shelly EM.
3. **Sollwerte** bestimmen: Modus, Sollleistung, SoC-Grenzen. Quelle ist MQTT (Home Assistant), die Zeitplan-Datei oder die Handwerte, je nach Betriebsart auf der Weboberfläche.
4. **Psbu berechnen** und senden.

Psbu entsteht aus zwei Regelkreisen, von denen je nach Lage der passende gewinnt (Ablöseregelung):
- **Netzkreis:** Abweichung des Netzes von der Nullpunkt-Regellage (`grid_power_margin`, z. B. 40 W leichter Bezug). Das ist die klassische Nulleinspeisung.
- **Batteriekreis:** Abweichung der Batterieleistung von ihrem Sollwert, z. B. „mindestens 2000 W laden“ oder „0 W halten“.

Beim Halten auf 0 W gibt es ein Totband (45 W) mit Einregelzeit, damit der SBU nicht dauernd um den Nullpunkt pendelt. Kurze Ausreißer der Messung werden bis 2 s ignoriert. Die Batteriemessung wirkt nur für ein kurzes Zeitfenster nach ihrem Eintreffen (3,1 s). Danach sendet BattCtrl 0, und der SBU hält seine Leistung, bis ein neuer Messwert kommt. So treibt ein veralteter Wert den SBU nicht weiter.

Die SoC-Grenzen `max_soc` und `min_soc` sperren Laden bzw. Entladen, jeweils mit Hysterese (2 %).

## Sättigungserkennung

Eine Batterie nimmt nicht immer so viel auf, wie BattCtrl fordert: Das BMS begrenzt den Strom (hoher SoC, Temperatur, Balancing), der Wechselrichter ist an seiner Leistungsgrenze, oder der Phasenschutz bremst. Diesen Zustand meldet BattCtrl als **Sättigung**, damit Home Assistant den Überschuss an Zusatzverbraucher geben kann (Heizstab, Wallbox, Steckerspeicher).

- **Eintritt:** Psbu liegt anhaltend über der Schwelle (100 W), aber die Batterie zieht nicht um mindestens 100 W nach. Steht die Batterie nahe einer bekannten Grenze (85 % der Wechselrichter-Grenze oder der BMS-Grenze aus 0x351), wird die Sättigung nach 6 s gemeldet, sonst erst nach 20 s. So täuscht die langsame Rampe des SBU nach PV-Sprüngen keine Sättigung vor.
- **Limit:** Die Leistung, bei der die Batterie hängt, ist `SaturationLimit`. Es folgt der Batterie nach oben. Nach unten folgt es nur, wenn 30 s lang deutlich mehr gefordert wird (Psbu > 300 W), also wenn die Grenze selbst sinkt. Nehmen dagegen Verbraucher zu viel ab, bleibt es stehen.
- **Stellgröße:** `SaturationSurplus` sagt den Verbrauchern, wie viel sie mehr nehmen dürfen (+) oder zurückgeben müssen (−). Die Batterie hat dabei Vorrang: Liegt sie unter ihrem Limit, wird der Wert negativ.
- **Prüfphase:** Bei `charge` wird `SaturationSurplus` alle 180 s für 20 s um 500 W gesenkt. Kann die Batterie doch mehr aufnehmen, steigt sie über ihr Limit, und die Sättigung endet. So lösen sich falsche Plateaus auf.
- **Austritt:** wenn die Batterie 3 s lang mehr als 200 W über dem höchsten Limit liegt; oder nach mindestens 60 s, wenn sie 30 s lang deutlich unter dem Limit liegt (500 W, bei kleinem Limit dessen Hälfte); oder sofort bei mehr als 1500 W Netzbezug ohne weitere Ladeforderung.
- **`full` / `empty`:** SoC an Max bzw. Min SoC. Dann ist Laden bzw. Entladen gesperrt, und der ganze Überschuss geht an die Verbraucher.

Alle Zeiten und Schwellen sind Parameter der Weboberfläche (siehe `parameter.md`).

## SoC-Adaption

Der SoC einer Lithium-Batterie driftet, wenn sie lange nicht voll geladen wird. Die SoC-Adaption lädt die Batterie deshalb gezielt auf 100 %, damit SoC-Anzeige und Zellbalancing neu abgleichen.

- **Start:** per MQTT (`soc_adaptation` = `start`) oder auf der Weboberfläche. Gespeicherte (retained) Startbefehle werden ignoriert, damit nicht jeder Neustart eine Adaption auslöst.
- **Ablauf:** Laden mit fester Leistung (3000 W), ohne SoC-Grenzen, Balancer an. Die Adaption übersteuert jede andere Vorgabe.
- **Ende:** SoC steht 3 s lang auf 100 %; oder Abbruch per MQTT bzw. Weboberfläche; oder nach der maximalen Laufzeit (5 h).
- **Merken:** Das Datum der letzten erfolgreichen Adaption liegt im EEPROM und übersteht Stromausfälle. `SocAdaptationAgeDays` meldet die Tage seitdem. Läuft der SoC ohne Programm auf 100 %, zählt das auch.

Wann eine Adaption fällig ist, entscheidet Home Assistant (z. B. alle drei Wochen bei guter PV-Prognose).

## Watchdog und Lebenszeichen

- **Hardware-Watchdog:** Läuft die Hauptschleife länger als 5 s nicht durch, startet der Arduino neu. Vor jedem Programmteil merkt er sich in einem RAM-Bereich, der den Neustart übersteht, wo er gerade ist. Nach einem Watchdog-Neustart meldet er diesen Teil als `HangStep`.
- **Lebenszeichen für Home Assistant:** `DiagVals/Watchdog` wechselt alle 60 s zwischen `true` und `false`. Ändert er sich nicht mehr, kann HA den Arduino z. B. über eine schaltbare Steckdose neu starten.
- **Heartbeat:** Jeder MQTT-Wert kommt spätestens alle 10 s, auch ohne Änderung. HA erkennt einen Ausfall dann per `expire_after`.
- **Speicher:** Fällt der freie RAM unter 4000 B, startet der Arduino kontrolliert neu (`lowmem`).
- **Start:** Bis die ersten Sollwerte von Home Assistant kommen, höchstens 30 s, hält BattCtrl die Batterie auf 0 W.

**Hochladen einer neuen Firmware:** Wegen des Watchdogs findet die IDE das Board nach dem automatischen Reset manchmal nicht wieder („Lost device after RESET“). Dann vor dem Hochladen die Reset-Taste zweimal schnell drücken (LED „L“ pulsiert) und erst danach „Hochladen“ klicken.

## Netzausfall

Der Eingang „Netz vorhanden“ (Pin 8) meldet, ob der SBU am Netz ist. Im Inselbetrieb sendet BattCtrl Psbu = 0, und der SBU versorgt das Haus selbst. Die Netzleistung des Home Managers wird dann nicht ausgewertet. Per MQTT wird `GridOn` = 0 gemeldet.

Fällt dagegen nur der Home Manager bzw. das Netzwerk aus (kein Datagramm seit 15 s), hält BattCtrl die Batterie auf 0 W, weil ohne Netzmessung keine sinnvolle Nulleinspeisung möglich ist.

## Weboberfläche und Zeitplan

![Weboberfläche von SBU_BattCtrl](weboberflaeche.png)

Unter `http://<IP des Arduino>/` zeigt eine Weboberfläche alle Messwerte, einen Verlauf und alle Parameter. Dort lassen sich die Betriebsart wählen (Auto, Datei, Hand), Handwerte setzen und Parameter speichern.

Optional lädt BattCtrl alle 30 min eine Zeitplan-Datei per FTP. Jede Zeile enthält Datum, Uhrzeit, Modus und Leistung, z. B. `01.01.2027 21:15:00 1 0`. Der Zeitplan wirkt, wenn kein MQTT-Sollwert gilt (Betriebsart Auto) oder immer (Betriebsart Datei). Die Uhrzeit kommt per NTP und läuft ganzjährig in Winterzeit.
