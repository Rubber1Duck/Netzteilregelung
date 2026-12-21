# Netzteilregelung

PlatformIO-Projekt für den Wemos D1 mini (ESP8266).

Die Firmware-Version wird in `src/main.cpp` über `FIRMWARE_VERSION` gepflegt.
Sie erscheint in der Startanimation, im Webinterface und als Zeichenkette
`version` im JSON-Status.

## Zugangsdaten

`src/secrets.example.h` nach `src/secrets.h` kopieren und WLAN, OTA-Passwort
und MQTT-Server eintragen. Falls der MQTT-Broker eine Anmeldung benötigt, dort
auch `mqtt_user` und `mqtt_pass` setzen. `src/secrets.h` wird von Git ignoriert
und darf nicht veröffentlicht werden. Auch die erzeugte Firmware enthält diese
Daten und darf nicht öffentlich weitergegeben werden.

## Startanimation

Beim Start setzen sich Pixel aus dem gesamten OLED innerhalb von etwa drei
Sekunden zu einem gefüllten Stern zusammen. Nach weiteren drei Sekunden
verwandelt er sich in den Schriftzug „PSTAR Tec“. Zwei Sekunden später erscheint
darunter „Charger Control“ und die Firmware-Version; nach weiteren drei
Sekunden folgt die normale Statusanzeige. Der Ausgang wird vor der Animation
abgeschaltet.

## Zeitsynchronisierung und Status

Nach der WLAN-Verbindung synchronisiert der ESP8266 seine Uhr im Hintergrund
per NTP über `pool.ntp.org` und versucht danach alle 12 Stunden eine erneute
Synchronisierung. Die Statusantworten
von `/data`, `/api/set` und dem MQTT-Topic `bosytro/psu/status` enthalten
`time` als Unix-Zeitstempel in Millisekunden (UTC). Bis zur ersten erfolgreichen
Synchronisierung ist `time` in HTTP-Antworten `null`; MQTT verbindet sich erst
danach, sodass auch MQTT-Befehle erst dann empfangen werden. Bei einem späteren
Verbindungsverlust läuft die Uhr weiter, ihre Genauigkeit kann dann aber abnehmen.

## OTA-Updates

1. In `src/secrets.h` ein eigenes, nicht leeres `ota_password` setzen.
2. Die Firmware einmal über USB mit der Umgebung `d1_mini` hochladen.
3. Für spätere Updates vor dem Upload dasselbe Passwort in der aktuellen
   PowerShell-Sitzung setzen und PlatformIO aus dieser Sitzung starten:

   ```powershell
   $credential = Get-Credential -UserName ota -Message "OTA-Passwort eingeben"
   $env:PLATFORMIO_UPLOAD_FLAGS = '--auth=' + $credential.GetNetworkCredential().Password
   & "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe" run -e d1_mini_ota -t upload
   Remove-Item Env:PLATFORMIO_UPLOAD_FLAGS
   Remove-Variable credential
   ```

   Das Passwort wird beim Upload als Prozessargument übergeben und kann auf
   dem Rechner für andere Benutzer sichtbar sein.
   Das Upload-Ziel ist `bosytro-psu.local`. Falls die Namensauflösung nicht
   funktioniert, kann stattdessen für die Sitzung mit
   `$env:PLATFORMIO_UPLOAD_PORT = 'IP-ADRESSE'` die am Display angezeigte
   IP-Adresse gesetzt werden.

OTA ist nur nach erfolgreicher Initialisierung und WLAN-Verbindung verfügbar.
Die Authentifizierung verschlüsselt das Firmware-Update nicht; nur in einem
vertrauenswürdigen Netzwerk verwenden. Bei einem Neustart werden die im EEPROM
gespeicherten Sollwerte wiederhergestellt. Das Verhalten der Netzteilausgänge
während des Updates und Neustarts hängt auch von der Hardware ab; vorher
prüfen und gegebenenfalls das Netzteil sicher abschalten.
