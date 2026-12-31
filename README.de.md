# PCL Spool Station

*English version: [README.md](README.md)*

Eine Filamentwaage mit NFC-Leser und Touchscreen für [Prusa Connect Local](https://github.com/prusa3d/prusa-connect), den selbst betriebenen Prusa-Connect-Server. Spule auflegen, und die Station liest ihren [OpenPrintTag](https://github.com/OpenPrintTag/openprinttag-specification), zeigt die Spule aus der Erweiterung **Materials**, speichert das Restgewicht, beschreibt Tags für Spulen ohne Tag und legt eine Spule in den Slot oder Kopf eines Druckers ein, MMU eingeschlossen. Das Repository heißt `pcl-spool-station`.

Es besteht aus zwei Teilen, beide in diesem Repository:

- **die Firmware** der Station (`firmware/`): ESP32-S3 mit 3,5"-Touchscreen (WT32-SC01 Plus), Wägezellenverstärker NAU7802 und NFC-Leser ST25R3916 (M5Stack Unit NFC). Englisch und Deutsch auf dem Bildschirm; weitere Sprachen und Farbschemata als Dateien zum Hochladen ([Sprachen und Farbschemata](docs/languages-and-skins.md), englisch).
- **die Erweiterung** für Prusa Connect Local (`extension/`): ein Modul aus einem kleinen Go-Prozess und einer Seite **Spool station**, die alle Stationen live zeigt und eine Spule an eine Station schicken kann.

Die Station weiß nichts über Materialien oder Datenbanken. Die Logik steckt in der Erweiterung, direkt neben Materials. Siehe [docs/architecture.md](docs/architecture.md) und die [Geräte-API](docs/device-api.md) (englisch).

Stand: **Beta (0.2.6)**. Gebaut gegen Prusa Connect Local **v0.1.0-beta.3**, geprüft gegen die Materials-API 0.3.1. Die Erweiterung ist gegen ein nachgebautes Materials und die OpenPrintTag-Beispiel-Tags getestet, die Logik der Firmware nativ; die Firmware baut für den ESP32-S3. Die Erweiterung lief auf Prusa Connect Local 0.1.0-beta.3 gegen eine simulierte Station. Die Firmware läuft auf der Station (WT32-SC01 Plus, NAU7802, M5Stack Unit NFC) gegen Prusa Connect Local 0.1.0-beta.3: Koppeln, Wiegen, Kalibrieren, Gewichte speichern, ICODE-SLIX2-Tags lesen und schreiben und Slots zuweisen funktionieren.

## Bildschirme

<p align="center"><img src="docs/screens/boot.png" width="480" alt="Startbildschirm: eine Spule auf einer Waage, das Display der Waage zählt beim Start bis 100 g"></p>

| | |
|---|---|
| ![Start](docs/screens/de/home.png) | ![Eine Spule](docs/screens/de/spool.png) |
| ![Spulen eines Materials](docs/screens/de/spools.png) | ![Einstellungen](docs/screens/de/settings.png) |
| ![Einrichtung](docs/screens/de/setup.png) | ![Kopplung](docs/screens/de/pairing.png) |

Gezeichnet vom Bildschirm-Simulator aus dem Code der Firmware (`cd firmware/sim && make docs`), mit erfundenen Daten. Der Startbildschirm zählt bis 100 g, während die Station startet; nach fünf Minuten ohne Bedienung zeigt sie dasselbe Bild als Bildschirmschoner.

## Funktionsweise

1. Die Station schickt Gewicht und erkannten Tag an die Erweiterung, etwa einmal pro Sekunde, solange sich etwas ändert.
2. Die Erweiterung liest den Tag. Die Instance-UUID eines OpenPrintTags ist die UUID der Spule in Materials; zusätzlich merkt sich die Erweiterung, welche Tag-UID zu welcher Spule gehört.
3. An der Station Material und Spule wählen oder anlegen, dann **Gewicht speichern**: Die Erweiterung trägt Bruttogewicht minus Leerspule als Restgewicht in Materials ein. Ein unbekanntes Leerspulengewicht fragt sie einmal ab und merkt es sich.
4. Eine Spule ohne Tag bekommt einen: Die Erweiterung baut das OpenPrintTag-Abbild, die Station schreibt es blockweise, liest jeden Block zurück, und die Erweiterung prüft es, bevor sie den Tag verknüpft.
5. Über Materials lässt sich eine Spule in ein Werkzeug oder einen MMU-Slot eines Druckers einlegen und wieder herausnehmen.
6. Auf der Seite **Spool station** sind alle Stationen live zu sehen, und man kann eine Spule an eine Station schicken, etwa zum Wiegen.

## Voraussetzungen

| Teil | Beispiel |
|---|---|
| Board | WT32-SC01 Plus (ESP32-S3, 16 MB Flash, 2 MB PSRAM, 3,5"-Touchscreen 480×320) |
| Waage | Wägezelle (1–5 kg) und NAU7802-Board am externen I2C-Anschluss (SDA 10, SCL 11) |
| NFC | M5Stack Unit NFC (ST25R3916) an SDA 13, SCL 14, I2C-Adresse 0x50 |
| Tags | NXP ICODE SLIX2 (ISO 15693), wie bei OpenPrintTag |
| Gehäuse | Die Druckteile von [OpenTag Station](https://www.printables.com/model/1885872-opentag-station) von 76cb auf Printables (nicht Teil dieses Repositorys) |
| Server | Prusa Connect Local v0.1.0-beta.3 oder neuer mit der Erweiterung Materials und einem Record-Store (siehe unten) |

## Erweiterung installieren

Sobald die Erweiterung im Prusa Plugin Marketplace veröffentlicht ist, wird sie in Prusa Connect Local unter **Settings → Extensions** installiert. Bis dahin einen Release-Ordner bauen und auf dem Server installieren (braucht Go 1.26, Node 22 und pnpm):

```bash
make core       # holt den Quellbaum von Prusa Connect Local nach extension/.core und baut dessen UI-Bibliotheken
make test-extension
make release    # baut extension/release/spool-station/ und extension/release/spool-station-<version>.tar.gz
prusa-connect module add github.com/gilbert-1705/pcl-spool-station@0.2.6 -from extension/release/spool-station -approve
```

Den Aufruf von `com.github.aux.prusa3d.materials` freigeben. Die Seite erscheint unter Extensions als **Spool station**.

Die Erweiterung legt Stationen, Kopplungen, Sprachen und Skins im Record-Store des Servers ab. Prusa Connect Local stellt ihn nur bereit, wenn ein Record-Backend deklariert ist, und der Einrichtungsassistent legt keins an. Ohne Backend startet der Server die Erweiterung nicht und nennt den Grund (`RESOURCE_RECORDS_UNSERVED`). Das Backend in der `config.yaml` des Servers eintragen und den Server neu starten:

```yaml
resources:
  db:
    records:
      type: core/sqlite
      config:
        path: config/config.d/records.db
``` Änderungen stehen in [CHANGELOG.md](CHANGELOG.md).

### Optionen

| Option | Standard | Bedeutung |
|---|---|---|
| `firmware_public_key` | leer | Öffentlicher ECDSA-P-384-Schlüssel (PEM oder base64-DER), mit dem die Station-Firmware signiert ist. Leer schaltet Firmware-Uploads ab. |
| `empty_weights` | Prusament (Karton) 193 g, Kunststoff 1 kg 250 g, Karton 1 kg 140 g | Leerspulengewichte, die die Station anbietet, wenn eine Spule keines hat, als Liste von `{label, grams}`. |

Weitere lassen sich an der Station hinzufügen, ohne die Optionen zu ändern: eine leere Spule auf die Waage legen, dann *Einstellungen → Waage → Leere Spule wiegen*, einen Namen eingeben und speichern. Die Erweiterung behält den Wert (Materials nimmt ein Leergewicht nur beim Anlegen einer Spule an), und jede Station bietet ihn ab dann an; die Seite listet sie unter *Leergewichte*, wo sie sich löschen lassen. Höchstens 30.

Firmware-Updates über die Seite brauchen bei der Installation zwei Freigaben: das Datenverzeichnis und die Upload-Route `PUT /stations/{id}/firmware` (bis 8 MiB). Einmal ein Schlüsselpaar mit `python3 firmware/tools/sign_firmware.py keygen …` erzeugen, den privaten Schlüssel aus dem Repository heraushalten und den ausgegebenen öffentlichen Schlüssel in `firmware_public_key` eintragen. Jeden Build mit `… sign --key … --version x.y.z firmware.bin out.pssfw` signieren und die `.pssfw` auf der Karte der Station hochladen; das kann nur die Person, die die Station gekoppelt hat. Die Firmware nimmt Updates nur an, wenn sie mit dem öffentlichen Schlüssel gebaut wurde: Der Build liest ihn aus `PSS_FIRMWARE_KEY_FILE` oder `~/firmware-signing.pub` (ohne ihn läuft sie normal und lehnt jedes Update ab). Die Station zeigt auf dem Startbildschirm *Update x.y.z* und installiert erst nach einem Tipp; sie prüft SHA-256 und Signatur, bevor sie das neue Image startet, und kehrt zur vorherigen Firmware zurück, wenn die neue innerhalb von drei Minuten keine Antwort vom Server bekommt.

## Station einrichten

1. Firmware flashen, entweder ein Release-Image oder ein eigener Build (siehe „Firmware: Release-Image oder eigener Build“ unten).
2. Beim ersten Start öffnet die Station das WLAN `PCL-Spool-xxxx`. Das Passwort steht auf dem Bildschirm der Station. Verbinden und `http://192.168.4.1` öffnen.
3. WLAN, Adresse von Prusa Connect Local (zum Beispiel `https://connect.example` oder `http://192.0.2.10:8080`), API-Token und Sprache eintragen. Den Token in Prusa Connect unter Settings → API credentials mit Umfang **operate** anlegen, und zwar nur für diese Station.
4. Bei einer `https://`-Adresse festlegen, wie die Station dem Server vertraut (Abschnitt „Nur bei https://“ im Formular):
   - **Fingerabdruck** (Standardweg): Feld leer lassen und speichern. Die Station verbindet sich, sendet nichts und zeigt den SHA-256-Fingerabdruck des Serverzertifikats unter Einstellungen und im Formular („Zuletzt vom Server gezeigt“). Mit dem Zertifikat im Browser vergleichen, eintragen und erneut speichern. Ab dann sendet die Station den Token nur an einen Server mit genau diesem Zertifikat. Nach einem Zertifikatswechsel den neuen Fingerabdruck eintragen; der Token bleibt.
   - **CA-Zertifikat**: das PEM der CA einfügen, die das Serverzertifikat ausgestellt hat (zum Beispiel die eigene Heim-CA). Geprüft werden Kette und Hostname; in der Adresse einen Hostnamen verwenden, keine IP-Adresse.
   - **Zertifikat nicht prüfen**: verschlüsselt, aber jedes Zertifikat wird angenommen. Nur für ein Netz, dem man vertraut.

   Ohne eine dieser Angaben lehnt die Station `https://`-Server ab.
5. Station koppeln: Sie zeigt einen 6-stelligen Code. In Prusa Connect die Seite „Spool station“ öffnen und den Code bei der Station mit „nicht gekoppelt“ eingeben. Ab dann kann nur diese Station mit dem Schlüssel, den sie erzeugt hat, als sie selbst auftreten; nach „Entkoppeln“ auf der Seite erzeugt sie einen neuen Schlüssel und zeigt einen neuen Code.
6. Die leere Waage tarieren und unter Einstellungen mit einem bekannten Gewicht kalibrieren.

Sprache und Aussehen lassen sich an der Station (Einstellungen → Sprache und Aussehen) oder je Station auf der Seite ändern.

WLAN oder Server später ändern: *Einstellungen → Verbindung → Netzwerk und Server* öffnen und wieder das Einrichtungs-WLAN verbinden. Die Station ist so lange offline; die Einrichtung schließt sich beim Verlassen der Einstellungen oder nach zehn Minuten. Für einen anderen Server oder eine schwächere Zertifikatsprüfung den API-Token neu eingeben.

### Firmware: Release-Image oder eigener Build

**Release-Image.** Jedes [Release](../../releases) enthält die Firmware, gebaut von GitHub Actions aus dem getaggten Commit:

- `pcl-spool-station-<version>-full.bin`: Bootloader, Partitionstabelle und Firmware in einer Datei, für das erste Flashen per USB:
  `esptool.py --chip esp32s3 write_flash 0x0 pcl-spool-station-<version>-full.bin`
- `pcl-spool-station-<version>-app.bin`: nur die Firmware, ohne Signatur.
- `pcl-spool-station-<version>.pssfw`: dieselbe Firmware, mit dem Schlüssel des Maintainers signiert, für Updates über die Seite.
- `SHA256SUMS` für alle.

In einem Release-Image steckt der öffentliche Firmware-Schlüssel des Maintainers. Es nimmt nur Updates an, die mit dessen Schlüssel signiert sind: den öffentlichen Schlüssel aus den Release-Notes in die Option `firmware_public_key` eintragen und die signierten `.pssfw` späterer Releases hochladen. Eigene Updates lassen sich dafür nicht signieren.

**Eigener Build.** Wer eigene Updates signieren will, baut die Firmware mit eigenem Schlüssel (braucht Python 3, Node 22 und PlatformIO 6.1). Einmal ein Schlüsselpaar erzeugen (`python3 firmware/tools/sign_firmware.py keygen --private ~/firmware-signing.pem --public ~/firmware-signing.pub`), dann `cd firmware && pio run -e station -t upload`. Der Build holt die NFC-Bibliothek, wandelt die Schriften um und baut den öffentlichen Schlüssel aus `~/firmware-signing.pub` (oder `PSS_FIRMWARE_KEY_FILE`) ein. Ohne Schlüsseldatei läuft die Firmware normal und lehnt jedes Update ab.

Der NFC-Treiber in jedem Firmware-Image ist Code von STMicroelectronics unter SLA0052: die Firmware nur mit dem ST25R3916-Leser verwenden, für den sie gebaut ist (siehe [NOTICE](NOTICE)).

## Netz und Sicherheit

- Die Station spricht nur mit der eingetragenen Adresse von Prusa Connect Local und schickt den API-Token als Bearer-Token. Die Erweiterung baut keine Verbindungen außerhalb von Prusa Connect auf; sie ruft Materials über den Host auf, im Namen der Person, der der Token gehört.
- Wo möglich `https://` als Serveradresse verwenden. Standardmäßig prüft die Station das Zertifikat des Servers gegen einen hinterlegten Fingerabdruck oder eine CA (siehe Einrichtung); es nicht zu prüfen, muss man ausdrücklich wählen. Bei `http://` geht der Token im Klartext durch das eigene Netz.
- Jede Station wird einmal mit einem Code von ihrem Bildschirm gekoppelt. Sie weist sich mit einem zufälligen Schlüssel aus, den sie selbst erzeugt hat; die Erweiterung speichert nur dessen SHA-256. Anfragen, die ohne diesen Schlüssel für eine Station sprechen, werden abgelehnt. Umbenennen, Aussehen und Auswahl ändern, Entkoppeln und Firmware-Updates kann nur die Person, die die Station gekoppelt hat; Sprachen, Farbschemata und gespeicherte Leergewichte teilen sich alle, die die Erweiterung bedienen dürfen.
- Das Einrichtungs-WLAN ist mit WPA2 geschützt; das Passwort ist bei jedem Start neu und steht nur auf dem Bildschirm der Station. Die Einrichtungsseite ist nur in diesem WLAN erreichbar.
- Details für Prüfende: [docs/security-notes.md](docs/security-notes.md) (englisch). Schwachstellen melden: [SECURITY.md](SECURITY.md).

## Entwickeln

```bash
make test       # Go-Tests der Erweiterung, native Tests der Firmware
make check      # Typprüfung der Seite
make assets     # nach Änderungen an firmware/lang/*.json oder firmware/skins/*.json
cd firmware/sim && make        # Bildschirme der Station am PC zeichnen (out/*.png)
cd firmware/sim && make docs   # und die Bilder in docs/screens erneuern
```

Benötigt werden Go 1.26, Node 22, pnpm 11, Python 3 und PlatformIO 6.1.

## Grenzen und Pläne

- Ein hinterlegter Fingerabdruck muss neu eingetragen werden, wenn sich das Zertifikat des Servers ändert (zum Beispiel ein erneuertes Let's-Encrypt-Zertifikat); ein CA-Zertifikat vermeidet das.
- Der API-Token liegt im NVS des ESP32 ohne Flash-Verschlüsselung. Wer die Station in der Hand hat, kann ihn auslesen; deshalb einen eigenen Token nur für die Station verwenden und ihn bei Verlust widerrufen. Auf Flash-Verschlüsselung wird bewusst verzichtet: Sie brennt eFuses unwiderruflich, ein Fehler kann das Board unbrauchbar machen, und die Station ließe sich nicht mehr per USB flashen.
- Geplant: Hardwarezustand auf der Seite, Lagerort beim Wiegen setzen.

## Credits

- Idee und Hardware-Design stammen von OpenTag Station von 76cb: die [Firmware](https://github.com/76cb/OpenTag-Station) und die [Druckdateien](https://www.printables.com/model/1885872-opentag-station), nach denen die Waage gebaut ist. Dieses Projekt ist eine eigene Software für Prusa Connect Local und seine Erweiterung Materials, geschrieben für diese Hardware; es enthält keinen Code, keine Texte und keine Dateien von OpenTag Station. Die Druckdateien liegen auf Printables unter den Bedingungen ihres Autors.
- [OpenPrintTag](https://github.com/OpenPrintTag/openprinttag-specification) von Prusa Research.
- Aufgebaut auf [Prusa Connect Local](https://github.com/prusa3d/prusa-connect) von Prusa Research a.s.

Weitere verwendete Werke und ihre Lizenzen stehen in [NOTICE](NOTICE).

## Lizenz

MIT, siehe [LICENSE](LICENSE).
