[English](../ROADMAP.md) · **Türkçe**

# Yol haritası

Amaç, PS5 oyunlarını oyun ile Mac arasında olabildiğince az katmanla Mac'e çevirmek. Her parçanın ne kadar ilerlediği, kaynak koddan sayılarak [ilerleme sayfasında](https://hedibravofox.github.io/AnyPS5-ARM-native/) gösterilir. Denenen oyunlar: [uyumluluk listesi](../user/COMPATIBILITY.md#türkçe).

✅ bitti · 🔧 sürüyor · ⏭️ sırada

## 1. Oyun kodu: native arm64 🔧

Oyunun x86-64 kodu, uygulaması hazırlanırken bir kere çevrilir. Tasarım: [NATIVE_ARM64.md](../dev/NATIVE_ARM64.md).

| | Adım |
|---|---|
| ✅ | Motor yalnızca arm64 için derleniyor ve CI bu derlemeyi test ediyor. |
| ✅ | Çevirici ve paketleme adımları main'de ([native mod](../user/tr/NATIVE.md)). |
| 🔧 | Ticari oyunların hâlâ ihtiyaç duydukları: istisnalar, bağlam geçişleri, V8'in yerleşik rutinleri ve MMX; açık pull request'lerde. |
| 🔧 | Yalnızca arm64 derlemesinde geçmeyen testler; [ctest-known-failures.txt](../../.github/anytogether-ci/ctest-known-failures.txt) dosyasında. |

## 2. Grafik: doğrudan Metal 🔧

| | Adım |
|---|---|
| ✅ | Grafikler, bu depoda Metal üzerine yazılmış bir Vulkan alt kümesiyle çalışıyor. |
| 🔧 | Sürücü, işini aradaki Vulkan çağrıları olmadan doğrudan Metal'e kaydediyor. |

## 3. Shader'lar: doğrudan Metal'in diline 🔧

| | Adım |
|---|---|
| ✅ | PS5 shader'ları önce SPIR-V'ye, sonra Metal'in shader diline çevriliyor. |
| 🔧 | Derleyici, SPIR-V olmadan Metal'in shader dilini kendisi yazıyor. |

## 4. Artık kullanılmayanları kaldırma ⏭️

| | Adım |
|---|---|
| ✅ | MoltenVK ve x86-64 macOS derlemesi. |
| ⏭️ | Yalnızca bu derlemelerin kullandığı kod ve Linux kodu. |

## Upstream

Mac'e özel olmayan düzeltmeler [boykopovar/AnyPS5](https://github.com/boykopovar/AnyPS5) projesine pull request olarak gider.
