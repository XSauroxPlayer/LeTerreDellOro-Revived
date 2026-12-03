# Le terre dell'oro Revived

*[Read in English](README.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![Il primo villaggio a 1280x720](docs/screenshot.png)

**Le terre dell'oro** (Jonquil Software / Buka Entertainment, 2002), l'edizione italiana del gioco di ruolo e
commercio *Spells of Gold*, su Windows 10 e 11 da una cartella, in widescreen.

Il gioco si aspetta di essere installato: legge la sua cartella dal registro e senza si ferma. Disegna con
DirectDraw 7 in modalità a 16 bit e riproduce i filmati iniziali con MCI a schermo intero, cosa che Windows 10 e
11 non fanno più. Inoltre il primo filmato usa il codec Indeo 4, che non sanno decodificare. Questo progetto gli
dà una sua `ddraw.dll` che risolve tutto questo. `sog.exe` e i dati del gioco sono quelli originali; la
costruzione della cartella converte il primo filmato e corregge un bug in cinque script del gioco.

## Giocare

1. Scarica `LeTerreDellOro-Revived.zip` dalla pagina [Releases](../../releases) e decomprimilo.
2. Avvia `Le terre dell'oro\sog.exe`.

Non serve installare niente né avere il CD. Il gioco va in una finestra senza bordi a schermo intero, scalata
sul monitor; Alt+Invio passa a una finestra e viceversa. I salvataggi vanno in `Data\save` dentro la cartella del
gioco: tienila in un posto dove si può scrivere (non in Programmi).

Per la mappa larga scegli **1024 x 768** nelle Opzioni del gioco: con questo port quell'opzione vuol dire la
risoluzione scritta in `sog.ini`, di base larga 1280 con l'altezza adatta alla forma del monitor (1280x720 su uno
schermo 16:9).

## Cosa sistema

- **Grafica.** La nuova `ddraw.dll` implementa il DirectDraw 7 che il gioco usa (superfici a 16 bit, palette,
  clipper) e mostra l'immagine con Direct3D 11 (GDI come riserva), scalata sul monitor con un filtro nitido.
- **Widescreen.** La terza opzione di risoluzione del gioco (1024x768, usata per la mappa) diventa qualunque
  misura fino a 2560x1020. Le località più strette dello schermo stanno al centro tra due bande nere, il pannello
  di controllo viene allargato e il mouse resta sopra la località. Menu, negozi, dialoghi e interni delle case
  restano a 800x600, come nell'originale.
- **Nessuna installazione.** La chiave d'installazione del gioco (`HKLM\SOFTWARE\Buka\Spells of Gold`) riceve
  come risposta la cartella del gioco; nel registro non viene scritto niente.
- **Filmati iniziali.** Li riproduce la DLL stessa (Video for Windows, scalati come il gioco); il primo viene
  convertito da Indeo 4 a Cinepak quando si costruisce la cartella. Esc, spazio, Invio o un clic li saltano.
- **Mouse.** Il cursore del gioco segue quello di Windows: la velocità è quella di Windows e la modalità finestra
  funziona a qualunque misura (il mouse DirectInput esclusivo originale resta disponibile).
- **Audio.** Windows dà per persi i suoni di un gioco che non è in primo piano; il gioco si fermava con "An error
  locking soundbuffer!". La DLL conserva i dati dei suoni e li ripristina.
- **Bug della missione delle gilde.** Nell'ultima missione di ogni gilda la prima frase del Grande Maestro nomina
  il capo della gilda che ti ha mandato ("#TargetName da #TargetTown mi disse..."), ma lo script passa una
  variabile mai impostata, quindi nome e città mancavano. `tools/fix_scripts.py` corregge i cinque script quando
  si costruisce il gioco.

## Stato

Provato su Windows 11: filmati iniziali, menu, opzioni, nuova partita, il primo villaggio a 1280x720 e 1720x720
(mappa, scorrimento, dialogo, inventario, scheda del personaggio, menu di gioco, schermata delle informazioni).
Non ancora provato: combattimento, entrare negli edifici e tornare, salvare e caricare, la modalità finestra in
una sessione lunga, la fine delle missioni delle gilde. Le segnalazioni sono benvenute.

## Impostazioni

`sog.ini`, accanto al gioco:

| Sezione | Chiave | Valori (il primo è quello di base) | Effetto |
| --- | --- | --- | --- |
| `[display]` | `mode` | `fullscreen`, `window` | fullscreen è una finestra senza bordi che copre il monitor |
| `[display]` | `resolution` | `auto`, `1024x768`, `LxA` | risoluzione della mappa: `auto` è larga 1280 con la forma del monitor; fino a 2560x1020 (per esempio `1720x720` per il 21:9) |
| `[display]` | `filter` | `sharp`, `smooth`, `nearest` | scala: pixel netti e uniformi, bilineare, o semplice ripetizione dei pixel |
| `[display]` | `integer_scale` | `0`, `1` | solo multipli interi (bordi neri) |
| `[display]` | `renderer` | `gpu`, `gdi` | Direct3D 11, oppure GDI se la scheda video dà problemi |
| `[mouse]` | `mode` | `absolute`, `relative` | il cursore del gioco segue quello di Windows, oppure il mouse DirectInput originale |
| `[mouse]` | `capture` | `1`, `0` | a schermo intero tiene il cursore dentro l'immagine mentre il gioco è in primo piano |
| `[video]` | `intro` | `1`, `0` | riproduce i filmati iniziali |
| `[debug]` | `log` | `1`, `0`, `2` | `ddraw_log.txt`: 0 niente, 1 avvio e problemi, 2 tutto |

## Compilare

Servono Python 3, 7-Zip, ffmpeg e Visual Studio 2022 con il C++. Il disco non è in questo repository: metti il
suo contenuto in una cartella chiamata `Le terre dell'oro` nella cartella del repository, oppure indica la cartella
o un'immagine del disco.

```
pwsh -File tools/make_dist.ps1 [-Disc "percorso\cartella o immagine del disco"]
```

Esegue `build.bat` (la DLL), `tools\build.py` (la cartella del gioco, direttamente dal disco: gli archivi
dell'installer li apre un nostro lettore, nessun installer viene eseguito), poi scrive `dist\Le terre dell'oro\` e
`dist\LeTerreDellOro-Revived.zip`. `build.bat` seguito da `python tools/build.py --force` crea la cartella di
prova `game\`.

| Percorso | Contenuto |
| --- | --- |
| `wrapper\src\` | i sorgenti di `ddraw.dll` (C): `ddraw.c`, `surface.c` DirectDraw; `present.c` la finestra e la presentazione Direct3D 11 / GDI; `patch.c` widescreen; `input.c` mouse; `sound.c`; `video.c` filmati; `registry.c` |
| `wrapper\sog.ini` | le impostazioni di base |
| `tools\` | `build.py`, `make_dist.ps1`, `is6extract.py` (archivi InstallShield 6), `fix_scripts.py` con `luapatch.py` e `luadis.py` (gli script Lua 4.0 compilati del gioco), `jtr.py` (file di testo), `run_test.ps1`, script di esportazione per Ghidra e strumenti di disassemblaggio |
| `NOTES.md` | come funzionano il gioco e il port, e le analisi dietro ogni correzione |

## Test

`tools\run_test.ps1` avvia il gioco, clicca e preme tasti ai secondi indicati, fa screenshot, lo chiude e stampa il
log. I clic sono nelle coordinate del gioco nella modalità indicata (800x600 di base, i menu):

```
pwsh -File tools/run_test.ps1 -Seconds 60 -Clicks "6:156,250 26:400,300 45:1003,522@1280x720" -Shots "30 50" -Front
```

Non parte se `sog.exe` è già in esecuzione. Variabili d'ambiente lette da `ddraw.dll`:

| Variabile | Effetto |
| --- | --- |
| `SOG_LOG_LEVEL=n` | livello del log, prevale su `[debug] log`; 2 aggiunge le statistiche dello schermo ogni 2 s, 3 i dettagli del mouse |
| `SOG_LOG=percorso` | file di log al posto di `ddraw_log.txt` |
| `SOG_SHOTS=n` | salva l'immagine mostrata ogni n secondi in `shots\` |

## Licenza

Il codice di questo repository è sotto [licenza MIT](LICENSE). Le terre dell'oro e i suoi dati appartengono ai
rispettivi titolari dei diritti.

## Supporto

Questo progetto è gratuito. Se ti è utile, puoi [offrirmi un caffè su Ko-fi](https://ko-fi.com/xsauroxplayer).
