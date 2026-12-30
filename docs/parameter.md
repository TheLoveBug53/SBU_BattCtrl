# Parameter der Weboberfläche

Alle Regelparameter sind zur Laufzeit auf der Weboberfläche (`http://<IP des Arduino>/`) einstellbar. „Speichern“ legt sie im EEPROM ab, „Standardwerte“ setzt sie auf die Vorgaben zurück. Per HTTP lassen sie sich auch direkt setzen: `/api/set?<Kürzel>=<Wert>`.

Die Vorgaben einiger Werte kommen aus `config.h` (Wechselrichter-Grenze, Ladeleistung der SoC-Adaption, Min SoC).

| Kürzel | Parameter | Vorgabe | Bereich |
|---|---|---|---|
| `gf` | Verstärkung Netz bei Einspeisung | 1 | 0,1 … 2 |
| `gd` | Verstärkung Netz bei Bezug | 1 | 0,1 … 2 |
| `gh` | Verstärkung Batterie halten (0 W) | 0,7 | 0,1 … 2 |
| `db` | Totband beim Halten | 45 W | 0 … 200 |
| `st` | Einregelzeit vor dem Totband | 10 s | 0 … 120 |
| `sp` | Ausreißer ignorieren bis | 2 s | 0 … 10 |
| `hy` | SoC-Hysterese an Max/Min SoC | 2 % | 0 … 10 |
| `mg` | Netz-Nullpunkt-Regellage ohne MQTT (+ = Bezug) | 40 W | -200 … 500 |
| `cw` | Wirkfenster CAN-Messwert | 3,1 s | 0,5 … 120 |
| `sw` | Wirkfenster Shelly-Messwert | 5 s | 0,5 … 120 |
| `xp` | Sättigung: Schwelle Psbu | 100 W | 20 … 1000 |
| `xd` | Sättigung: Batterie folgt ab | 100 W | 20 … 1000 |
| `xt` | Sättigung: Erkennungszeit an Grenze | 6 s | 1 … 60 |
| `xr` | Sättigung: Rücknahmezeit | 30 s | 0,5 … 120 |
| `bq` | Batterieleistung aus: 0 = SBU (0x305), 1 = BMS (0x356) | 0 | 0 … 1 |
| `ms` | Min SoC ohne MQTT (0 = aus) | 17 % | 0 … 90 |
| `ap` | SoC-Adaption: Ladeleistung | 3000 W | 500 … 5000 |
| `ah` | SoC-Adaption: max. Laufzeit | 5 h | 0,5 … 24 |
| `pw` | Gegenprüfung SBU/BMS: max. Abweichung (0 = aus) | 1500 W | 0 … 5000 |
| `pi` | Sättigung: Prüfung alle (0 = aus) | 180 s | 0 … 1800 |
| `pd` | Sättigung: Prüfdauer | 20 s | 5 … 120 |
| `po` | Sättigung: Prüfabschlag auf Surplus | 500 W | 100 … 2000 |
| `xm` | Sättigung: Mindesthaltezeit | 60 s | 0 … 600 |
| `xb` | Sättigung: Rücknahme ab (unter Grenze) | 500 W | 100 … 3000 |
| `xs` | Sättigung: Grenze senken ab Psbu | 300 W | 100 … 3000 |
| `xg` | Sättigung: Sofort-Ende ab Netz gegen | 1500 W | 300 … 10000 |
| `xu` | Sättigung: Erkennungszeit sonst | 20 s | 5 … 120 |
| `xw` | Sättigung: Wechselrichter-Grenze | 4200 W | 1000 … 10000 |
