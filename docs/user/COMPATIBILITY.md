# Compatibility

[English](#tested-games) · [Türkçe](#türkçe)

## Tested games

Only games run on this fork's native engine are listed: the game's code translated to arm64, no Rosetta, and graphics on the Metal driver. Results from the older x86-64 engine and from other systems do not count here; AnyTogether keeps [its own list](https://github.com/AnyTogether/AnyPS5-ARM/blob/main/docs/user/COMPATIBILITY.md).

| Game | Title ID | State | FPS | Mac | Tested by | Date | Engine commit |
|---|---|---|---|---|---|---|---|
| Hollow Knight: Voidheart Edition | PPSA34971 | Reaches gameplay and plays smoothly | about 120 | M5 Pro | the fork's owner, while playing | 2026-12-22 | translator 068fb0d486f, runtime fd0ce830f05, libraries from local branches not all on main yet |

Shaders still go through SPIR-V. A build of main does not reproduce this result until those branches are merged.

## Adding a result

Open a pull request that adds one row, or updates the game's row, with:
- **State:** how far the game got, in one plain sentence: does not start, reaches the menu, reaches gameplay, or can be finished. Say what goes wrong, if anything does.
- **FPS:** what you saw or measured, and where in the game if it varies.
- **Mac:** the chip.
- **Tested by:** who ran it.
- **Date:** the day of the run.
- **Engine commit:** `git rev-parse --short=11 HEAD` of the build you ran. If it was not a build of main, name the branch as well.

Test the native arm64 engine with the Metal driver only. Do not add screenshots, videos or game files.

## Türkçe

Yalnızca bu fork'un yerel motorunda denenen oyunlar listelenir: oyunun kodu arm64'e çevrilir, Rosetta kullanılmaz, grafikler Metal sürücüsünden geçer. Eski x86-64 motorunun ve başka sistemlerin sonuçları burada yer almaz.

Denenen oyunlar [yukarıdaki tabloda](#tested-games): Hollow Knight: Voidheart Edition (PPSA34971) oynanışa ulaşıyor ve M5 Pro'da yaklaşık 120 FPS ile akıcı çalışıyor (22 Aralık 2026). Sonuç eklemek için tabloya bir satır ekleyen bir pull request aç: durum, FPS, Mac, deneyen kişi, tarih ve motorun commit'i.
