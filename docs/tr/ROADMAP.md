[English](../ROADMAP.md) · **Türkçe**

# Yol haritası

Amaç, PS5 oyunlarını oyun ile Mac arasında olabildiğince az katmanla Mac'e çevirmek. Aşağıdaki beş adım sıralıdır: iki adım çakışırsa önce gelen önceliklidir. Her adımın ne kadar ilerlediği, kaynak koddan sayılarak [ilerleme sayfasında](https://hedibravofox.github.io/AnyPS5-ARM-native/) gösterilir.

✅ bitti · 🔧 sürüyor · ⏭️ sırada

## Temel: native arm64 🔧

Oyunun x86-64 kodu, uygulaması hazırlanırken bir kere çevrilir. Tasarım: [NATIVE_ARM64.md](../dev/NATIVE_ARM64.md).

| | Adım |
|---|---|
| ✅ | Motor yalnızca arm64 için derleniyor ve CI bu derlemeyi test ediyor. |
| ✅ | Çevirici ve paketleme adımları main'de ([native mod](../user/tr/NATIVE.md)). |
| ✅ | İstisnalar, bağlam geçişleri, V8'in yerleşik rutinleri ve MMX. |
| 🔧 | Başka oyunların ihtiyaç duyacağı komutlar ve sistem fonksiyonları. |
| 🔧 | Yalnızca arm64 derlemesinde geçmeyen testler; [ctest-known-failures.txt](../../.github/anytogether-ci/ctest-known-failures.txt) dosyasında. |

## 1. SPIR-V'yi kaldırma 🔧

| | Adım |
|---|---|
| ✅ | Derleyici, varsayılan olarak Metal'in shader dilini kendisi yazıyor. |
| 🔧 | Programların ve testlerin kullandığı, hâlâ SPIR-V üzerinden geçen işlemler; tessellation da bunların arasında. |
| 🔧 | Sürücünün bir shader'ın SPIR-V sürümünden hâlâ okuduğu bilgiler, örneğin kaynak listesi. |
| 🔧 | SPIR-V metnini denetleyen testler bunun yerine Metal metnini denetleyecek. |
| ⏭️ | SPIR-V, yazıcısı ve kütüphaneleri kaldırılacak. O zaman hâlâ eksik olan bir işlem, programı işlemin adını veren bir hatayla durduracak. |

## 2. Doğrudan Metal 🔧

| | Adım |
|---|---|
| ✅ | Grafikler, MoltenVK olmadan, bu depoda Metal üzerine yazılmış bir Vulkan alt kümesiyle çalışıyor. |
| 🔧 | Pencere ve MoltenVK'den kalanlar. |
| ⏭️ | Render pass'ler, pipeline'lar, görüntüler ve bellek, komut kaydı ve ekrana sunma; her seferinde bir grup. |
| ⏭️ | Vulkan katmanı, başlık dosyaları ve adları kaldırılacak. |

## 3. Uygulama bu motorda 🔧

| | Adım |
|---|---|
| ✅ | Launcher, motor klasöründe çevirici varsa native uygulamalar hazırlıyor. |
| 🔧 | Launcher'da bir oyunun kurulumdan oynamaya kadar çalışması. Şimdiye kadar yalnızca küçük test programları denendi. |
| ⏭️ | Launcher'ın Rosetta yolu kaldırılacak. |

## 4. Linux ve Windows kodunu kaldırma 🔧

| | Adım |
|---|---|
| ✅ | Başka sistemlere yönelik derlemeler ve x86-64 macOS derlemesi. |
| 🔧 | Motorda, testlerde ve araçlarda yalnızca bu derlemelerin kullandığı kod. |

## 5. Performans ⏭️

| | Adım |
|---|---|
| ⏭️ | Shader'lar derlenirken daha az duraklama ve çizim başına işlemciye daha az iş. |

## Upstream

Bu fork, [boykopovar/AnyPS5](https://github.com/boykopovar/AnyPS5) ve [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM) projelerine dayanır. Burada yapılan değişiklikler bu fork'ta kalır.
