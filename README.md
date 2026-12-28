# PICO PLAYGROUND

20 Arcade-Spiele als **eine Firmware in C** für den **PicoBoy Color Plus** (RP2350,
Display 240×280, Joystick, Tasten A und B). Jedes Spiel hat seine eigene Welt: eigenes
Aussehen, eigene Geräusche und eine eigene Musik, von knuffig bis futuristisch, und
drei Modi (NORMAL, FAST, EXTREME).

Pico Playground ist der Nachfolger von [SPARKADE](https://github.com/hcl1981/pbc-sparkade),
das nicht mehr gepflegt wird. Die Spielregeln von 19 Spielen stammen von dort, NEON RAIN ist neu.

![Die 20 Spiele im Menü](bilder/menue.png)

Aufspielen: [`dist/pico-playground.uf2`](dist/pico-playground.uf2) auf das Laufwerk des
PicoBoy ziehen (BOOT halten und einstecken) oder mit PBC+ Autoflash.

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
| ABYSS DIVER | CAVEX | U-Boot in der Unterwasserhöhle |
| CLOUD CAT | SKYHOP | Katze auf Wolken |
| NEON RAIN | – (neu) | Seitwärts-Shooter: Polizeigleiter in der Megastadt bei Nacht und Regen |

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

Die Firmware meldet sich am USB als „PBC+ PICO PLAYGROUND“ und lässt sich ohne
BOOT-Taste ersetzen (PBC+ Autoflash, `picotool load -f`).

## Lizenz

Quelltext unter der MIT-Lizenz (`LICENSE`), die Schrift Lato unter der SIL Open Font
License (`LICENSE.lato`).
