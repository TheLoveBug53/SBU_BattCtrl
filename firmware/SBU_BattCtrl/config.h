/*
  BattCtrl - Anlagenkonfiguration
  ===============================
  Version 2.1.0, Stand 2026-12-30
  SPDX-License-Identifier: MIT

  Alles, was von der eigenen Anlage abhaengt, steht hier.  Zugangsdaten und
  Netzwerkadressen gehoeren dagegen in secrets.h (Vorlage: secrets.example.h).

  Die Regelparameter (Verstaerkungen, Saettigungserkennung, SoC-Adaption usw.)
  sind zur Laufzeit auf der Weboberflaeche einstellbar und werden im EEPROM
  gespeichert.  Die Werte hier sind nur die Vorgaben fuer den ersten Start bzw.
  fuer "Standardwerte" auf der Weboberflaeche.

  Hinweis: Batteriekapazitaet und Zellzahl braucht BattCtrl nicht.  SoC, Spannung
  und Strom kommen fertig vom Sunny Backup (CAN 0x305) bzw. vom BMS (0x356).
*/
#pragma once

// --- Pins (Arduino UNO R4 Minima mit Ethernet-Shield W5500 und MCP2515-CAN-Modul) ---
// Praefix BC_, weil z. B. PIN_LED im UNO-R4-Core schon belegt ist.
#define CFG_PIN_SD_CS     4     // SD-Karte auf dem Ethernet-Shield (wird nur abgewaehlt)
#define CFG_PIN_LED       5     // Status-LED (auf der Weboberflaeche schaltbar)
#define CFG_PIN_RELAY1    6     // Balancer-Relais Batteriepack 1 (an = HIGH)
#define CFG_PIN_RELAY2    7     // Balancer-Relais Batteriepack 2 (an = HIGH)
#define CFG_PIN_GRID_ON   8     // Multifunktionsrelais SBU "Public Grid": HIGH = Netz da (Pull-up im Kabel)
#define CFG_PIN_CAN_CS    9     // Chip-Select MCP2515
#define CFG_PIN_ETH_CS   10     // Chip-Select W5500

// --- Leistungsgrenzen ---
#define CFG_TARGET_POWER_MAX_W   5000.0   // Grenze fuer target_power (Betrag)
#define CFG_INVERTER_LIMIT_W     4200.0   // Vorgabe "Saettigung: Wechselrichter-Grenze": ab 85 % davon schnelle Erkennung
#define CFG_ADAPT_POWER_W        3000.0   // Vorgabe "SoC-Adaption: Ladeleistung"

// --- SoC-Grenzen bis zur ersten Vorgabe von Home Assistant ---
#define CFG_MAX_SOC_DEFAULT      85       // Max SoC [%] (Handwert und Startwert)
#define CFG_MIN_SOC_DEFAULT      17.0     // Vorgabe "Min SoC ohne MQTT" [%], 0 = aus

// --- CAN ---
// Die SMA-Doku nennt 500 kBit/s.  Bei einem MCP2515-Modul mit 8-MHz-Quarz ergibt begin(1E6)
// in der Bibliothek "CAN" (Sandeep Mistry) tatsaechlich 500 kBit/s.  Bei 16-MHz-Quarz: 500E3.
#define CFG_CAN_BITRATE          1E6
#define CFG_CAN_RX_BMS_ALARMS    true     // auch 0x35A (Alarme/Warnungen) und 0x351 (Ladegrenzen) des BMS empfangen

// --- Batteriemessung per Shelly EM (optional, Ersatz wenn CAN-Werte fehlen) ---
#define CFG_USE_SHELLY_DEFAULT   true
#define CFG_TOPIC_SHELLY         "shellies/shellyem-XXXXXXXXXXXX/emeter/0/power"   // eigene Geraete-ID eintragen

// --- Zeitplan-Datei (FTP) ---
#define CFG_SCHEDULE_FILE        "/NAS/BatCtrl.txt"   // Pfad auf dem FTP-Server, auf der Weboberflaeche aenderbar

// --- Uhrzeit (NTP) ---
#define CFG_NTP_SERVER           132, 163, 96, 1      // time.nist.gov; IP-Adresse, kein DNS
#define CFG_TIME_ZONE            1                    // MEZ, ganzjaehrig ohne Sommerzeit-Umschaltung

// --- MQTT ---
#define CFG_MQTT_CLIENT_ID       "HomeBatteryArduino"
