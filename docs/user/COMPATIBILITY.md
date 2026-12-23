# Compatibility

[English](#tested-games) · [Türkçe](#türkçe)

## Tested games

Only games run on this fork's native engine are listed: the game's code translated to arm64, no Rosetta, and graphics on the Metal driver. Results from the older x86-64 engine and from other systems do not count here; AnyTogether keeps [its own list](https://github.com/AnyTogether/AnyPS5-ARM/blob/main/docs/user/COMPATIBILITY.md).

| Game | Title ID | State | FPS | Mac | Tested by | Date | Engine commit |
|---|---|---|---|---|---|---|---|
| Hollow Knight: Voidheart Edition | PPSA34971 | Reaches gameplay and plays smoothly; saving and loading work | about 120 | M5 Pro | an automated run on the maintainer's Mac | 2026-12-23 | c44bab4bfe1 |
| Minecraft | PPSA17221 | Reaches gameplay: walking, digging, saving and loading work. Slow in the world | about 15 to 20 in the world | M5 Pro | an automated run on the maintainer's Mac | 2026-12-23 | c44bab4bfe1 |
| Grand Theft Auto V | PPSA04263 | Loads a save and reaches gameplay. Slow on a first start, while its shaders are compiled | not measured yet with its shaders ready | M5 Pro | an automated run on the maintainer's Mac | 2026-12-23 | c44bab4bfe1 |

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

Denenen oyunlar [yukarıdaki tabloda](#tested-games): Hollow Knight: Voidheart Edition (PPSA34971) oynanışa ulaşıyor ve M5 Pro'da yaklaşık 120 FPS ile akıcı çalışıyor (23 Aralık 2026). Minecraft (PPSA17221) ve Grand Theft Auto V (PPSA04263) da oynanışa ulaşıyor, ama henüz yavaş. Sonuç eklemek için tabloya bir satır ekleyen bir pull request aç: durum, FPS, Mac, deneyen kişi, tarih ve motorun commit'i.
