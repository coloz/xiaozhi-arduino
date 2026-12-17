#pragma once

// Copy to Secrets.h. Never commit real Wi-Fi credentials or service tokens.
#define XIAOZHI_WIFI_SSID "YOUR_WIFI_SSID"
#define XIAOZHI_WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// Empty URL selects secure official provisioning and automatic device identity.
// For a direct self-hosted server, set all applicable values below. WSS requires
// the server's PEM root CA; use a raw string literal, e.g. R"PEM(...certificate...)PEM".
#define XIAOZHI_WEBSOCKET_URL ""
#define XIAOZHI_AUTHORIZATION ""
#define XIAOZHI_PROTOCOL_VERSION 2
#define XIAOZHI_ROOT_CA ""
