[English](../NATIVE.md) · **Türkçe**

# Native mod: PS5 oyunları Apple silicon'da Rosetta olmadan

PS5 oyunları x86-64 kodu; Apple silicon arm64 çalıştırıyor. Bu fork oyunun kodunu, uygulama hazırlanırken kendi [çeviricisiyle](../../../tools/translator) **bir kere** arm64'e çevirir ve arm64 için derlenmiş sistem kütüphaneleriyle birleştirir. Hiçbir şey Rosetta altında çalışmaz. Grafikler bu depodaki [Metal sürücüsünden](../../../core/libs/prx/libSceAgcDriver/Execution/src) geçer.

Uygulamanın programı bir `Mach-O 64-bit executable arm64` dosyasıdır ve Etkinlik Monitörü "Tür" sütununda **Apple** gösterir.

Hangi oyunların denendiği ve ne kadar ilerledikleri: [uyumluluk listesi](../COMPATIBILITY.md#türkçe). Homebrew DOOM (`PPSA99666`) da eski bir derlemede native çalıştı: launcher 60 FPS, attract demo ve E1M1 oyunun kendi 35 FPS'inde.

## Gereksinimler

- Apple silicon Mac (M1 veya üstü), macOS 15 veya üstü
- Xcode komut satırı araçları: `xcode-select --install`
- `brew install cmake ninja llvm` (çevirici LLVM kullanır). Capstone, `3rdparty/capstone` submodule'ünden gelir.
- Oyun: şifresi çözülmüş bir dump (fake-signed SELF'ler olur)

## Derleme

Deponun kökünden, submodule'ler indirilmiş olarak:

```sh
cmake -S . -B build-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build-arm64 all libs
cmake -S tools/translator -B build-translator -G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR=$(brew --prefix llvm)/lib/cmake/llvm
ninja -C build-translator
```

## Bir oyundan uygulama yapma

`MyGame` dump klasörüdür: içinde `eboot.bin` ve `sce_sys` bulunur ve yalnızca okunur. `work`, çevrilen parçalar için yeni bir klasördür.

```sh
python3 tools/package_native_title.py prepare --dump MyGame --work work
python3 tools/package_native_title.py translate --work work --translator build-translator
python3 tools/package_native_title.py link --work work --libs build-arm64/core/libs/libs --translator build-translator
python3 tools/package_native_title.py bundle --work work --libs build-arm64/core/libs/libs --dump MyGame "My Game.app"
python3 tools/package_native_title.py check "My Game.app"
```

1. **`prepare`**, `eboot.bin`'i ve oyunun bütün modüllerini bulur, açar ve `work/title.json` içinde listeler.
2. **`translate`** bunları çevirir; `--jobs` başka bir sayı vermedikçe aynı anda dört tane. Büyük bir oyun uzun sürer ve `work` içinde birkaç GB ister. Adım kaldığı yerden devam eder.
3. **`link`** her şeyi tek bir arm64 programda birleştirir. `--libs` klasörünü içeren motor derlemesini okur, bu yüzden o derleme klasörünü silme; başka yere kopyalanmış kütüphaneler için derlemeyi `--build` ile göster ya da çağrı tablolarını `package_native_title.py host-abi` ile bir kere yazdırıp dosyayı `--host-abi` ile ver. Hiçbir arm64 kütüphanesinin sağlamadığı import'lar `work/link/stubbed.txt` dosyasına yazılır; biri çağrılırsa oyun onun adıyla durur.
4. **`bundle`** `.app`'i yazar. Oyunun verileri için dump'a bağlanır; `--copy-game` verileri uygulamanın içine kopyalar.
5. **`check`** uygulamayı geri okur: her dosya arm64 ve imzalı mı, her import'un karşılığı var mı.

Kendi modülü olmayan bir program için `tools/translator/package_native_app.py` işi tek adımda yapar:

```sh
python3 tools/translator/package_native_app.py --eboot MyGame/eboot.bin --game MyGame \
    --libs build-arm64/core/libs/libs --translator build-translator "My Game.app"
```

## Çalıştırma

Uygulamaya çift tıkla ya da terminalden `open "My Game.app"` ile başlat.

Çıktı `~/Library/Logs/AnyPS5/<title id>.log` dosyasına, shader önbelleği `~/Library/Caches/org.anyps5.<title id>` klasörüne gider.

### İşe yarayan ayarlar

| Değişken | Etkisi |
|---|---|
| `APS5_NATIVE_TRACE=1` | host'tan oyun koduna her çağrıyı (thread girişleri, callback'ler) loglar |
| `APS5_PAD_SCRIPT=/yol/script.txt` | verilen zamanlarda kol tuşlarına basar, otomatik denemeler için; her satır bir olaydır, örneğin 6 saniye sonra Çarpı için `6000 cross` |
| `APS5_PRESENT_OCCLUDED=1` | pencere kapalıyken de çizmeye devam eder |

Bütün değişkenler: [ENVIRONMENT.md](../../dev/ENVIRONMENT.md).

## Testler

```sh
python3 tools/translator/tests/run_native_fixtures.py build-translator build-arm64/core/libs/libs
```

Küçük PS5 programlarını çevirir, çalıştırır ve çıktılarını karşılaştırır: import'lar, aritmetik, vektör ve x87 komutları, switch atlama tabloları, oyun ile kütüphaneler arasındaki çağrılar. Bazıları aynı C dosyasının x86-64 derlemesiyle karşılaştırılır; bunun için testleri çalıştıran Mac'te Rosetta gerekir. Oyun oynarken hiçbir zaman gerekmez.

## Kısaca nasıl çalışıyor

1. **Çeviri:** `aps5-translator` eboot'un x86-64 kodunu Capstone ile çözüyor, her fonksiyonu x86 register durumu üzerinde LLVM IR'a çeviriyor; LLVM bunu optimize edip arm64 kodu üretiyor. Fonksiyonlar giriş noktasından, sembollerden, relocation'lardan, çağrı hedeflerinden, `lea` ile alınan kod adreslerinden ve switch atlama tablolarından bulunuyor.
2. **Bellek:** oyunun belleği host'un belleği, yani okuma ve yazmalar aynı adreslerde düz okuma/yazma olarak kalıyor.
3. **Kütüphanelere çağrılar:** oyunun sistem fonksiyonu çağrısı doğrudan arm64 kütüphaneye gidiyor; argümanlar x86 register'larından arm64 register'larına taşınıyor. Değişken argümanlı fonksiyonlar (`printf`, `sscanf`...) oyunun argümanlarını x86 usulü okuyor.
4. **Oyuna geri çağrılar:** thread girişleri ve callback'ler host'un doğrudan çağırdığı oyun adresleri. Oyunun imajı çalıştırılabilir olmadığından çağrı hata veriyor; runtime bu hatayı yakalayıp çevrilmiş fonksiyonu çalıştırıyor.
5. **Thread başına:** her thread'in kendi x86 register durumu, yığını ve PS5'in beklediği düzende TLS bloğu var.

Tasarım ayrıntıları ve zor kısımlar: [NATIVE_ARM64.md](../../dev/NATIVE_ARM64.md).

## Bilinen sınırlar

- Şimdiye kadar az sayıda ticari oyun denendi ve bazıları yavaş çalışıyor: bkz. [uyumluluk listesi](../COMPATIBILITY.md#türkçe).
- Henüz desteklenmeyen bir komut ya da fonksiyon, oyunu onun adını veren bir mesajla durdurur.
- Yeni üretilen NaN'ler arm64'te pozitif, x86'da negatif; NaN'in işaretine bakan kod farklı davranabilir.
