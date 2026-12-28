# PICO PLAYGROUND: jedem Spiel seine eigene Welt

PICO PLAYGROUND ist eine zweite Fassung von SPARKADE ([pbc-sparkade](https://github.com/hcl1981/pbc-sparkade), wird nicht mehr gepflegt).
Die Spielregeln sind dieselben, aber jedes der 19 Spiele hat ein eigenes Aussehen, einen
eigenen Namen, eigene Geräusche und eine eigene Musik: von knuffig bis futuristisch.

Diese Datei ist die Arbeitsanweisung für das Umgestalten eines Spiels. Kommentare im Code
sind englisch wie bisher.

## Was sich ändert und was nicht

**Bleibt genau wie in SPARKADE:** Spielregeln, Physik, Steuerung, Punkte, Schwierigkeit,
die drei Modi, Dateiname und Symbolname (`src/games/volthop.c`, `game_volthop`), die
Reihenfolge im Menü. An `update()` wird nur angefasst, was Ton oder Texte betrifft.

**Wird neu:**

- `name`, `sub`, `help[3]` (je höchstens 30 Zeichen), `unit`, `verdict()`-Texte, die
  Beschriftungen im HUD und alle Meldungen im Spiel, passend zur Welt. Englisch,
  Großbuchstaben wie bisher.
- alles, was `draw()` und `icon()` malen: Figuren, Gegner, Hintergrund, Farben, Effekte.
- `pal`, `ui`, `song` im `sp_game_t` (siehe `src/sp.h`).
- die Geräusche: eigene kleine Funktionen in der Datei statt der allgemeinen `sp_sfx_*`,
  wo es zur Welt passt, und `sp_voice()` in `start()` für die Klangfarbe.

Die Welt soll man auf den ersten Blick erkennen: Wer von einem Spiel zum nächsten
blättert, soll nicht das Gefühl haben, dasselbe in anderer Farbe zu sehen. Also nicht nur
umfärben, sondern die Dinge neu zeichnen (ein Kaninchen mit Ohren, Karotten, Traktoren,
ein Bach mit Seerosenblättern), mit gefüllten Flächen, Schatten, kleinen Bewegungen.
Die Neon-Linien mit Glühen (`sp_glow_*`, `sp_bolt`) sind das Aussehen von SPARKADE und
gehören nur noch in Welten, die ausdrücklich futuristisch sind.

Keine Figuren, Namen oder das Aussehen bekannter fremder Spiele nachbauen.

## Die Welten

| Datei | war | neuer Name | Welt | Kästen | Musik |
|---|---|---|---|---|---|
| `zyklo.c` | ZYKLO | BUZZ HIVE | Eine Biene kreist um die Wabenmitte, Wabenwände aus Wachs rücken heran. Honiggelb, Bernstein, warmes Braun. | ROUND | summend, beschwingt, Swing |
| `plasmacut.c` | PLASMACUT | ICE SLICE | Ein Pinguin sägt Stücke aus einer Eisscholle; der Kern ist ein Eisbär oder Walross, die Funken sind Robben/Krabben auf dem Rand. Helles Eis, tiefblaues Wasser. | ROUND | kühl, verspielt, Glöckchen |
| `orbitax.c` | ORBITAX | HORIZON ESCAPE | Ein Raumschiff flieht aus einem Schwarzen Loch durch Trümmerringe. Science-Fiction: Schwarz, Violett, Akkretionsscheibe in Orange. | NEON | sphärisch, treibend, Moll |
| `volthop.c` | VOLTHOP | BUNNY HOP | Ein Kaninchen hüpft über Feldwege (Traktoren, Heuwagen), Bäche (Seerosenblätter, Baumstämme) und Gleise (Zug nach Warnung); von hinten kommt ein Unwetter oder ein Fuchs. Sammelt Karotten. Wiese, Blumen. | ROUND | fröhlich, hüpfend, Dur |
| `slingz.c` | SLINGZ | VINE TIME | Ein Äffchen schwingt an Lianen von Ast zu Ast über einem Fluss; statt Sturmkugeln Wespennester oder Stachelfrüchte, statt Volts Bananen. Dschungel, sattes Grün, Abendhimmel. | ROUND | Trommeln, Kalypso |
| `warprush.c` | WARPRUSH | GEARSHAFT | Steampunk: ein Schacht aus Messing und Kupfer, die Sperren sind Zahnräder, man steuert eine kleine Dampfkapsel. Die Räder sind Speichenräder (nur der Reifen deckt), damit man das nächste Rad dahinter sieht: deckende Platten waren zu schwer. | BLOCK | mechanisch, tickend, Marsch |
| `zapbrick.c` | ZAPBRICK | TOFFEE BREAK | Süßwarenladen: Steine aus Schokolade, Karamell und Bonbons, die Kugel ist eine Kaugummikugel, das Paddel eine Waffel, die Kapseln sind eingewickelte Bonbons. Rosa, Creme, Schokobraun. | ROUND | zuckersüß, Spieluhr |
| `bastionz.c` | BASTION Z | SPOOK TOWER | Ein Zauberer auf seinem Turm in einer Spuknacht blitzt Fledermäuse, Geister und Kürbisse weg; die Nova ist ein Zauberspruch. Nachtviolett, Mond, Kürbisorange, Giftgrün. | BLOCK | schaurig-komisch, Moll, Orgel |
| `neonbite.c` | NEONBITE | CHEESE CHASE | Eine Maus sammelt Krümel in einer Küche (Wände wie Fliesen/Regale), vier Katzen jagen sie; an den Ecken liegt Käse, danach flüchten die Katzen. Warme Küchenfarben. | ROUND | flink, schleichend, Pizzicato |
| `serpex.c` | SERPEX | MUNCH MUNCH | Eine Raupe im Gartenbeet frisst Blätter und Beeren und wird länger (der Spielzeugzug TINY TRAIN ist verworfen: er hätte Fahrgäste überfahren); goldener Apfel als Bonus. Feld 14 × 14 statt 22 × 22. | ROUND | Eisenbahnrhythmus, Dur |
| `synapse.c` | SYNAPSE | FROG CHOIR | Vier Frösche auf Seerosenblättern singen eine Folge vor, man singt sie nach; nachts am Teich mit Mond und Glühwürmchen. Jeder Frosch hat seinen Ton. | ROUND | ruhig, nächtlich; die Töne der Frösche bleiben klar erkennbar |
| `fluxpair.c` | FLUXPAIR | SUSHI MATCH | Paare von Sushi-Tellern finden; die Karten sind Teller/Deckel, die Symbole Nigiri, Maki, Garnele und so weiter; der Ladebalken ist der Appetit. Creme, Schwarz, Lachsrot, Holz. | BLOCK | pentatonisch, leicht |
| `neondrift.c` | NEONDRIFT | TUMBLEWEED | Wilder Westen: ein Steppenläufer rollt einen Wüstenpfad hinab, weicht Kakteen und Kisten aus, springt über Holzrampen, sammelt Sheriffsterne. Sand, Terrakotta, Sonnenuntergang, Tafelberge. | BLOCK | Western, Banjo, Galopp |
| `vectorjet.c` | VECTORJET | PAPER ACE | Ein Papierflieger in einer Welt aus Heftpapier: kariertes Papier als Hintergrund, alles wie mit Bleistift und Buntstift gezeichnet, Gegner sind Kritzelmonster, Radiergummis, Tintenkleckse. Heller Hintergrund! | BLOCK | frech, Schulhof, Pfeifen |
| `drainline.c` | DRAINLINE | WATERWORKS | Wasserrohre verlegen: vom Wasserhahn zur Blume/Gießkanne, Wasser fließt blau durch Kupferrohre, die x2-Knoten sind Ventilräder. Gartenboden oder Bauplan in Blau-Weiß. | BLOCK | gemütlich, tröpfelnd, Walzer |
| `conquerx.c` | CONQUERX | GERM WARS | Unter dem Mikroskop: zwei Sorten Bakterien/Schleimkleckse mit Gesichtern erobern eine Petrischale. Laborgrün gegen Pink, glibberig. | ROUND | blubbernd, schräg |
| `apexwire.c` | APEXWIRE | SUNSET GLIDE | Achtziger-Jahre-Abendrot: große Streifensonne, Palmen- oder Bergsilhouetten, Straße in Pink und Türkis. Synthwave. | NEON | Synthwave, Arpeggio |
| `cavex.c` | CAVEX | ABYSS DIVER | Ein kleines U-Boot in einer Unterwasserhöhle: Schub sind Luftblasen, Treibstoff ist Sauerstoff, die Kerne sind Perlen, die Pads Tauchstationen, die Lasertore Quallen oder Stromkabel. Tiefblau, Biolumineszenz. | ROUND | ruhig, geheimnisvoll, tief |
| `skyhop.c` | SKYHOP | CLOUD CAT | Eine Katze springt von Wolke zu Wolke in den Himmel: Trampoline statt Federn, Regenwolken zerfallen, Krähen statt Drohnen, ein Ballon statt Jetpack. Pastellhimmel, der mit der Höhe zum Sternenhimmel wird. | ROUND | luftig, leicht, Dur |

Die Angaben sind Richtung, kein Korsett: Wenn beim Spiel etwas anderes besser passt
(ein Gegner, der sich anders bewegt, als hier angenommen), nimm das Passende und halte
die Welt stimmig. Der Name darf geändert werden, wenn er im Menü nicht passt.

## Technik

### Farben und Kästen

```c
static const sp_pal_t pal[3] = {    /* NORMAL, FAST, EXTREME */
    /* accent            bright             bg               bg2 */
    { { 255, 190, 40 },  { 255, 236, 170 }, { 24, 14, 4 },   { 58, 36, 10 } },
    ...
};
```

- Die drei Modi sollen dieselbe Welt in drei Stimmungen sein (Tag, Abend, Nacht oder
  Sommer, Herbst, Winter), nicht mehr blau, rot, violett.
- `bg` und `bg2` müssen dunkel sein: Menükarte, HUD-Kästen und Game-Over-Tafel schreiben
  helle Schrift darauf. `bright` muss auf beiden gut lesbar sein.
- `ui`: `SP_UI_ROUND` (rund, weich), `SP_UI_BLOCK` (eckig, doppelter Rand), `SP_UI_NEON`
  (schräg, glühend). ROUND und BLOCK sind deckend gefüllt.
- Im Spiel selbst darf der Hintergrund hell sein (Himmel, Papier, Eis). Dann gilt:
  `sp_text()` **addiert** Licht und ist auf Hell unsichtbar; eigener Text auf hellem Grund
  braucht `sp_text_ink()` mit dunkler Farbe. `sp_hud*`, `sp_banner`, `sp_box`, `sp_panel`
  sind in ROUND/BLOCK deckend dunkel und bleiben lesbar.
- `sp_backdrop()` malt nur noch in NEON-Welten das Gitter; die meisten Welten malen ihren
  Hintergrund selbst (`sp_clear`, `sp_fill` zeilenweise für Verläufe).
- Die runden Ecken des Displays (Radius 42) verdecken weiterhin, was dort liegt; Texte und
  Zahlen bleiben, wo sie in SPARKADE sind.
- Die große Ziffernschrift `SP_F_N` kennt nur Ziffern und ` .:-+x%smRINGSTEPWAV`.

### Musik und Ton

```c
static const sp_song_t song = {
    .bpm = 132, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 8 },
    .ch = {
        "l8 o5 e g e c d f d <b> | c e g >c< g e c4",     /* Melodie */
        "l4 o3 c g c g | c g c2",                          /* Bass */
    },
};
```

- Zwei Stimmen, Notation siehe `src/sp.h`. 8 bis 16 Takte, die sich gut wiederholen
  lassen: Das Stück läuft minutenlang in Schleife und im Menü auf der Karte. Lieber
  schlicht und eingängig als nervös.
- Beide Stimmen müssen gleich lang sein. Der PC-Bau prüft das beim Start eines Spiels und
  meldet `SONG NAME: ok, ...` oder den Fehler. Es muss `ok` dastehen.
- Kleiner Lautsprecher: Melodie in Oktave 4 bis 6, Bass in 3 (darunter hört man wenig).
  Lautstärke höchstens 10 (Melodie) und 8 (Bass), damit die Effekte darüber liegen.
- Eigene Melodie schreiben, keine bekannten Stücke.
- Das Gerüst startet `song` mit dem Spiel (in FAST und EXTREME etwas schneller) und
  hält es bei Game Over an. Ein Spiel darf `sp_music()` selbst rufen.
- Effekte: `sp_voice(SP_WV_...)` in `start()` gibt allen Tönen des Spiels die Klangfarbe
  (TRI weich, PULSE/THIN quäkig, SAW rau). Eigene Effekte aus `sp_tone`, `sp_sweep`,
  `sp_noise` bauen: ein Hüpfer klingt anders als ein Blitz. Effekte bleiben kurz
  (unter 150 ms), es gibt nur eine Effektstimme.

### Tempo

Das Gerät rechnet mit 150 MHz. Der PC-Bau meldet am Ende `drawing N us on average`.
Miss vor dem Umbau denselben Ablauf mit dem unveränderten Spiel und bleib danach höchstens
beim Anderthalbfachen. Teuer sind: Fließkomma je Pixel, `sp_disc`/`sp_circle` in großer
Zahl, weiche Linien (`sp_line_add`, `sp_glow_*`) in großer Zahl, `sp_dim`. Billig sind
`sp_fill`, `sp_line`, `sp_tri`, `sp_poly_fill`.

Speicher wie bisher: Stack 4 KB (keine großen lokalen Felder), statische Daten klein,
Größeres aus `sp_alloc()`.

### Bauen und prüfen

```sh
ONLY=volthop tools/host.sh /pfad/zum/eigenen/ordner/host     # nur dieses Spiel, es ist dann Spiel 0
cd /pfad/zum/eigenen/ordner && ./host "w40 b w40 smenu; g0,0; w120 sa; +u w30 -u w60 sb; p"
python3 tools/shot.py --corners --zoom 2 --sheet blatt.png menu.ppm a.ppm b.ppm
```

Skriptsprache siehe Kopf von `tools/host.c`. Der Bau läuft mit `-Werror` und den
Sanitizern; es darf keine Meldung kommen.

Für jedes Spiel ansehen (die Bilder wirklich öffnen und betrachten):

1. die Menükarte (Name passt in die Breite, Bild auf der Karte, Hilfetexte),
2. das laufende Spiel in allen drei Modi, mit Eingaben, in mehreren Spielsituationen
   (alle wichtigen Dinge des Spiels sollen einmal im Bild gewesen sein),
3. die Game-Over-Tafel (lesbar, Urteilstext passt),
4. mit `--corners`: nichts Wichtiges in den roten Ecken.

Was auf den Bildern nicht gut aussieht, verbessern und noch einmal ansehen. Am Ende läuft
das Spiel in jedem Modus mindestens 60 Sekunden ohne Meldung der Sanitizer (bei Spielen,
die ohne Eingabe sofort enden, mit Eingaben oder mehreren Anläufen).
