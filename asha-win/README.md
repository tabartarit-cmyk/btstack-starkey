# asha-win — phase 1

Portage Windows du code Bluetooth de **Pico-ASHA-Starkey** (scan, appairage,
connexion des deux appareils, canal L2CAP ASHA) sur BTstack + cle USB WinUSB.
Le son n'est pas encore capture : par defaut, **aucun son n'est envoye**.

## Compilation

Via GitHub Actions (`.github/workflows/build-asha-win.yml`) : MinGW-w64, pas
Visual Studio. Deux executables sont produits dans l'artefact `asha-win-windows` :

- `asha-win.exe` : scan LE etendu, comme le firmware Pico ;
- `asha-win-legacyscan.exe` : scan LE classique, a essayer si le premier ne recoit
  aucune publicite.

L'artefact contient aussi `rtl8761bu_fw` et `rtl8761bu_config` (firmware Realtek
telecharge depuis linux-firmware, redistribuable). Gardez-les **dans le meme dossier
que l'executable** : au demarrage, le programme les envoie a la puce (comme le fait le
pilote Windows). Sans ces fichiers, la puce reste sur sa ROM. `--no-firmware`
desactive ce chargement.

Le dossier `asha-win/` doit se trouver a la racine du depot BTstack.

## Utilisation

    asha-win.exe                  phase 1 : connexion seulement, pas de son
    asha-win.exe --scan-all       affiche toutes les publicites BLE recues (diagnostic)
    asha-win.exe --forget         oublie les appairages enregistres
    asha-win.exe --tone [N]       signal de test 440 Hz tres faible (phase 2)
    asha-win.exe --list-devices   liste les peripheriques de rendu Windows
    asha-win.exe --capture [NOM]  envoie le son Windows (loopback WASAPI) vers les aides
    asha-win.exe --capture --volume N     volume fixe N % (ignore le curseur Windows)
    asha-win.exe --capture --max-volume N plafond du curseur (defaut 70 %)
    asha-win.exe --capture --follow-mute  le muet Windows coupe aussi les aides
    asha-win.exe --latency N      tampon de capture en ms (defaut 40) : plus grand = plus robuste
    asha-win.exe --no-auto-sync   desactive la compensation automatique gauche/droite
    asha-win.exe --priority P     priorite : idle (la plus basse), below, normal, above, high (defaut)
    asha-win.exe --no-mmcss       n'utilise pas MMCSS (above/high)
    asha-win.exe --no-boost       equivaut a --priority normal --no-mmcss
    asha-win.exe --dig-thr N      seuil d'attenuation numerique, en pas ASHA (ex. -123), enregistre
    asha-win.exe --min-vol N      volume minimal, en pas ASHA (defaut -240), enregistre
    asha-win.exe --le-acl-len N   force la taille des fragments ACL LE (essai : 251)

La cle doit utiliser le pilote WinUSB (Zadig). Branchez-la, lancez le
programme, mettez les aides en mode appairage. Ctrl-C arrete proprement.
Toutes les 5 s, une ligne `[scan]` indique combien de publicites sont recues.
Les appairages sont enregistres dans `btstack_<adresse>.tlv` (dossier courant).
Un journal HCI complet est ecrit dans `hci_dump.pklg` (lisible avec Wireshark).

## Patch de BTstack

`CMakeLists.txt` copie `src/hci.c` dans le dossier de compilation et y ajoute une ligne
(variable `asha_le_acl_len_override`, option `--le-acl-len`). Le depot BTstack n'est pas modifie.

## Ce qui vient du Pico

`src/` et `lib/` sont les fichiers du depot Pico-ASHA-Starkey, inchanges sauf
`asha_audio.c` (ajout de `#include <stdint.h>`) et `hearing_aid.cpp` (le scan n'utilise plus
la liste blanche du controleur : la puce Realtek avec firmware ne resout pas les
adresses privees des aides ; le filtrage des appareils appaires est fait cote hote
dans `win/asha_bt_win.cpp`, avec leurs IRK ; et l'envoi du volume, qui est maintenant
reessaye si l'ecriture est refusee, ce qui arrivait toujours a la 2e aide car le transport
USB est occupe par l'envoi vers la 1re). `shim/` remplace quelques
en-tetes du SDK Pico. `win/` contient la colle : point d'entree, journal console
a la place de la liaison serie, reglages persistants, signal de test.
Licence : voir LICENCE (Pico-ASHA-Starkey) ; BTstack est sous licence BlueKitchen
(usage personnel / non commercial).

## Capture du son (phase 3)

`--capture` recupere ce que Windows envoie a un peripherique de rendu (le peripherique
par defaut, ou celui dont le nom contient NOM), le reechantillonne en 16 kHz stereo et
l'envoie aux aides. Le volume ASHA suit le curseur Windows de ce peripherique ; il
demarre muet et est plafonne a 70 % par defaut. Windows continue de jouer le son sur le
peripherique capture : choisissez un peripherique que vous n'ecoutez pas (sortie HDMI
d'un ecran sans haut-parleurs, haut-parleurs debranches) ou un cable audio virtuel.

Pendant la capture : touches `+` / `-` (volume, 2 % par pression, dans la limite du
plafond), `m` (muet). Le muet Windows du peripherique est ignore par defaut (on peut
ainsi couper les haut-parleurs sans couper les aides) ; `--follow-mute` le reprend.
Chaque changement de volume est affiche (`[volume] ...`).

## Regularite du son

Au demarrage, le programme eleve sa priorite, desactive la limitation d'energie que
Windows 11 applique aux programmes en arriere-plan et inscrit ses threads audio dans
MMCSS ("Pro Audio"). Les lignes `[audio]` donnent le plus grand retard de la boucle
principale et du thread de capture ; un retard superieur a 25 ms est signale a part.
Si le programme est retarde, il saute le son en trop (message `retard absorbe`) au lieu
de produire plusieurs paquets d'un coup, ce qui faisait redemarrer tout le flux.
Ne cliquez pas dans la fenetre de la console : l'edition rapide de Windows y met le
programme en pause (a desactiver dans Proprietes > Options de la console).

## Synchronisation gauche/droite

Les deux liaisons Bluetooth ont leurs rendez-vous (evenements de connexion) decales d'une
valeur quelconque entre 0 et 20 ms, et chaque aide joue son paquet des qu'elle le recoit :
ce decalage s'entend entre les deux oreilles. Le programme mesure le rythme de chaque
liaison (retours de tampon HCI), eloigne l'envoi des paquets d'un rendez-vous s'il en est
trop proche, et retarde le son de l'aide qui recoit en premier (`[sync]` dans la console).
Logique testee dans `tests/test_sync.cpp`. `--no-auto-sync` desactive tout cela.

Chaque ligne `[audio]` indique aussi la charge processeur du programme (en % d'un coeur).

## Journal asynchrone

Ecrire dans la console Windows bloque l'appelant une dizaine de ms. Toutes les messages passent
donc par `logf()` (`win/logger_win.cpp`), qui met le texte en file ; un thread distinct l'ecrit.
Sans cela, chaque ligne `[audio]`/`[sync]` retardait l'envoi d'un paquet et pouvait le faire
arriver 20 ms plus tard sur une des deux aides. Le `retard max` de la boucle principale
(ligne `[audio]`) doit maintenant rester nettement sous 10 ms.

## Securite

Les aides auditives recoivent un son : testez toujours avec un volume
tres bas, aides hors des oreilles pour le premier essai avec `--tone`.
Sans `--tone`, aucun son n'est envoye.
