/*
  BattCtrl - Zugangsdaten und Netzwerkadressen (VORLAGE)
  =====================================================
  Version 2.1.0, Stand 2026-12-30
  SPDX-License-Identifier: MIT

  Diese Datei nach secrets.h kopieren und dort die eigenen Werte eintragen.
  secrets.h gehoert NICHT ins Repository (steht in .gitignore).
*/
#pragma once

// --- Ethernet (feste Adresse, kein DHCP) ---
static uint8_t   mac[6] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01 };   // eindeutige MAC im eigenen Netz
static IPAddress ip(192, 168, 1, 77);                               // feste IP des Arduino

// --- Sunny Home Manager (Speedwire-Multicast) ---
static IPAddress multicastIP(239, 12, 255, 254);   // SMA-Standard, nicht aendern
static const int multicastPort = 9522;             // SMA-Standard, nicht aendern
static const uint32_t serialSMA = 1900000000UL;    // Seriennummer des eigenen Home Managers (Typenschild / Sunny Portal)

// --- MQTT-Broker ---
#define MQTT_HOST "192.168.1.10"
#define MQTT_PORT 1883
#define MQTT_USER "mqtt-benutzer"
#define MQTT_PASS "mqtt-passwort"

// --- FTP-Server fuer die Zeitplan-Datei (optional) ---
#define FTP_CLIENT 192, 168, 1, 20        // IP-Adresse als vier Zahlen mit Komma
#define FTP_PORT   21
#define FTP_USER   "ftp-benutzer"
#define FTP_PASS   "ftp-passwort"
