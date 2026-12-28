# Canon LBP-1120 sous Windows 10/11 64 bits

[English](README.md)

Pilote non officiel pour la **Canon LASER SHOT LBP-1120** (USB, CAPT v1, `VID_04A9&PID_262B`).
Canon n'a jamais publié de pilote 64 bits. Ce projet permet d'imprimer depuis n'importe quelle application Windows.

## Installation

1. Branchez l'imprimante et allumez-la.
2. Téléchargez `canon-lbp1120-windows-x64.zip` dans les [Releases](../../releases) et extrayez-le.
3. Lancez `install.bat` et acceptez la demande administrateur. Répondez `O` pour imprimer une page de test.
4. Imprimez sur **Canon LBP-1120**.

Ni Internet ni Zadig ne sont nécessaires. Le programme n'est pas signé : si SmartScreen vous avertit, cliquez sur
*Informations complémentaires*, puis *Exécuter quand même*. Pour tout retirer, lancez `uninstall.bat`.

Si le clic droit sur un PDF ne propose pas *Imprimer*, ouvrez-le et faites `Ctrl+P` : ce menu dépend de votre lecteur PDF.

## Fonctionnement

```
Application -> Microsoft PS Class Driver -> 127.0.0.1:9100 -> lbp1120.exe (service)
            -> Ghostscript (1 bit, 600 dpi) -> libcapt -> usbprint.sys -> imprimante
```

- Le service n'écoute que sur localhost.
- Ghostscript tourne sous le compte limité `LocalService`.
- Un message s'affiche en cas de bourrage, de capot ouvert, de manque de papier ou de cartouche absente.
- Journal : `C:\ProgramData\LBP1120\journal.txt`. Il contient le numéro de série de l'imprimante : retirez-le avant de publier le journal.

## État du projet

| Testé sur une imprimante réelle | Pas encore testé |
|---|---|
| Windows 10 et Windows 11, 64 bits | Messages de bourrage et de manque de papier |
| Images, PDF de 5 pages | Autres imprimantes CAPT v1 |

A4 uniquement : les autres formats sont mis à l'échelle. Noir et blanc, 600 dpi, recto.

libcapt vise aussi les LBP-800, LBP-810, LBP-1210 et LBP-3200. Ce programme refuse volontairement toute imprimante
autre que la LBP-1120, mais il peut servir de point de départ.

## Compilation

Voir [Build](README.md#build) : `build.ps1` télécharge les outils, vérifie leur SHA-256 et crée le zip dans `dist`, sans rien installer.

Diagnostic : `lbp1120.exe etat` (lit l'état, n'imprime rien) et `lbp1120.exe test` (imprime une page de test).

## Licence

BSD 2 clauses, voir [LICENSE](LICENSE). Le zip contient aussi Ghostscript (AGPL v3) : voir [THIRD_PARTY.md](THIRD_PARTY.md).
Le plus difficile, le protocole CAPT, est l'œuvre de [libcapt](https://github.com/darkvision77/libcapt).

Fourni tel quel, sans garantie ni support. Projet sans lien avec Canon.
