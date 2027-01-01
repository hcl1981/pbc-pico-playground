# PICO PLAYGROUND

32 Arcade-Spiele (**20 für einen Spieler, 14 Duelle nur für zwei Spieler mit zwei
Geräten am USB-C-Kabel**; FROG CHOIR und GERM WARS gibt es in beiden Fassungen)
als **eine Firmware in C** für den **PicoBoy Color Plus** (RP2350, Display 240×280,
Joystick, Tasten A und B). Jedes Spiel hat seine eigene Welt: eigenes Aussehen, eigene
Geräusche und eine eigene Musik, von knuffig bis futuristisch, und drei Modi.

Pico Playground ist der Nachfolger von [SPARKADE](https://github.com/hcl1981/pbc-sparkade),
das nicht mehr gepflegt wird. Die Spielregeln von 19 Einzelspieler-Spielen stammen von
dort, NEON RAIN sowie die komplette 2P-USB-Link-Sammlung sind neu.

![1 Spieler: die 20 Spiele für einen Spieler im Menü](bilder/menue.png)

Aufspielen: [`dist/pico-playground.uf2`](dist/pico-playground.uf2) auf das Laufwerk des
PicoBoy ziehen (BOOT halten und einstecken) oder mit PBC+ Autoflash.

## Für 1 Spieler (20 Spiele)

| Spiel | in SPARKADE | Welt |
|---|---|---|
| BUZZ HIVE | ZYKLO | Biene im Wabenstock |
| ICE SLICE | PLASMACUT | Pinguin auf der Eisscholle |
| HORIZON ESCAPE | ORBITAX | Raumschiff am Schwarzen Loch |
| BUNNY HOP | VOLTHOP | Kaninchen über Feldwege, Bäche und Gleise |
| VINE TIME | SLINGZ | Äffchen an Lianen |
| GEARSHAFT | WARPRUSH | Dampfkapsel im Messingschacht |
| TOFFEE BREAK | ZAPBRICK | Süßwarenladen |
| SPOOK TOWER | BASTION Z | Zauberer in der Spuknacht |
| CHEESE CHASE | NEONBITE | Maus und Katzen in der Küche |
| JADE SERPENT | SERPEX | Schlange im Laternengarten |
| FROG CHOIR | SYNAPSE | Frösche am Teich |
| SUSHI MATCH | FLUXPAIR | Sushi-Teller |
| TUMBLEWEED | NEONDRIFT | Wilder Westen |
| BLUEPRINT ACE | VECTORJET | Luftkampf auf der Blaupause |
| WATERWORKS | DRAINLINE | Wasserrohre |
| GERM WARS | CONQUERX | Bakterien in der Petrischale |
| SUNSET GLIDE | APEXWIRE | Achtziger-Abendrot |
| ABYSS DIVER | CAVEX | U-Boot-Rettungsmission: gestrandete Taucher bergen & zur Unterwasserstation bringen |
| CLOUD CAT | SKYHOP | Katze auf Wolken |
| NEON RAIN | – (neu) | Seitwärts-Shooter: Polizeigleiter in der Megastadt bei Nacht und Regen |

## Für 2 Spieler: 2P USB LINK (14 Duelle, nur zu zweit)

Zwei PicoBoy Color Plus einfach direkt mit einem **USB-C-zu-USB-C-Kabel** verbinden:
Host- und Join-Rolle werden automatisch ausgehandelt. Startet ein Spieler ein Spiel aus
der Rubrik **2P USB LINK** (`21 / 21`), zieht der gekoppelte zweite PicoBoy automatisch
mit (sobald er im Hauptmenü, 2P-Menü oder auf dem Game-Over-Schirm ist – auf dem
Startbild bleibt reguläres USB für Autoflash ohne BOOT-Taste aktiv) und läuft im
deterministischen 60-Hz-Lockstep.

Die Duelle lassen sich **nur zu zweit** spielen, mit zwei Geräten: Einen Computergegner
gibt es nicht. Zwölf der 14 sind eigene Spiele, FROG CHOIR VS und GERM WARS VS sind die
Zweispieler-Fassungen der gleichnamigen Einzelspieler-Spiele.

![2 Spieler: die 14 Duelle, nur zu zweit mit zwei Geräten am USB-C-Kabel](bilder/menue_2p.png)

| Spiel | Welt & Spielprinzip |
|---|---|
| CIRCUIT CLASH | Lichtrenner-Duell auf einer bestückten Leiterplatte (Tron) |
| STOMP GLADE | Hasen-Sprungduell im Märchenwald mit Sprungpilzen (Jump 'n Bump) |
| POWDER KEEP | Schwarzpulver-Gewölbe-Duell mit Kisten, Power-ups & Bombenkick |
| DESK RALLY | Micro-Autorennen über Schreibtisch, Werkbank und Bistrotisch |
| BARON SKIES | Doppeldecker-Luftkampf rund um Zeppelin, Wolken und Ballons |
| KABUTO RING | Käfer-Sumo im Tempel-Dohyo, auf der Eisscholle und am Vulkan |
| SCOPE DUEL | Vektor-Raumkampf auf einem analogen Oszilloskop / Vectrex |
| AIR PUCK | Air-Hockey & Tischtennis aus eigener Perspektive pro Gerät |
| TANK RIDGE | Rundenbasiertes Panzer-Artillerieduell über zerstörbarem Gelände |
| QUAD DROP | Vier-gewinnt im klassischen 3D-Spritzguss-Plastikrahmen |
| TOURNAMENT CHESS | Vollständiges Schach mit Staunton-Figuren & automatischer Brettdrehung |
| GRID PEN | Käsekästchen auf Karopapier, Millimeterpapier und Kreidetafel |
| FROG CHOIR VS | 2-Spieler-Merkduell am Froschteich |
| GERM WARS VS | 2-Spieler-Bakterienduell in der Petrischale |

## Was gegenüber SPARKADE anders ist

- Jedes Spiel bringt seine Farben für die drei Modi (`pal`), seinen Kastenstil (`ui`:
  schräg-leuchtend, rund oder eckig) und sein Lied (`song`) mit; Menükarte, HUD und
  Game-Over-Tafel richten sich danach.
- Musik: zwei Stimmen unter den Effekten, notiert als Notenfolge im Quelltext
  (`sp_song_t` in `src/sp.h`). Im Menü spielt das Lied der gezeigten Karte.
- Effekte haben eine wählbare Klangfarbe (`sp_voice`).
- Bestwerte liegen getrennt von denen aus SPARKADE: Wer zwischen beiden Firmwares
  wechselt, fängt jeweils bei null an.

Wie ein Spiel umgestaltet wird, steht in [`WELTEN.md`](WELTEN.md).

## Bauen

```sh
PICO_SDK_PATH=/pfad/zum/pico-sdk ./build.sh      # ergibt dist/pico-playground.uf2
tools/host.sh /tmp/host                          # PC-Bau zum Testen, siehe tools/host.c
```

Die Firmware meldet sich am USB als „PICO PLAYGROUND“ und lässt sich ohne
BOOT-Taste ersetzen (PBC+ Autoflash, `picotool load -f`).

## Lizenz

Quelltext unter der MIT-Lizenz (`LICENSE`), die Schrift Lato unter der SIL Open Font
License (`LICENSE.lato`).
