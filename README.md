# SCAN PRO — ESP32-S2 Mini Barcode Reader

SCAN PRO reads EAN-13 barcodes with a phone camera and sends the digits to a computer as USB keyboard input. The browser interface and first-time Wi-Fi setup are available in Turkish and English. It is an experimental personal project.

<p>
  <a href="https://github.com/aaytun-cyber/scanpro-barcode-reader" style="display:inline-block;box-sizing:border-box;margin:4px 8px 4px 0;padding:9px 14px;border:1px solid #17663a;border-radius:6px;font-weight:600;text-decoration:none;background:#17663a;color:#fff;">View on GitHub</a>
  <a href="https://github.com/aaytun-cyber/scanpro-barcode-reader/archive/refs/heads/main.zip" style="display:inline-block;box-sizing:border-box;margin:4px 8px 4px 0;padding:9px 14px;border:1px solid #17663a;border-radius:6px;font-weight:600;text-decoration:none;background:transparent;color:#17663a;">Download Source Code (ZIP)</a>
</p>

## Current release

- Firmware: v3.0.5
- Board: ESP32-S2 Mini, 4 MB flash
- Framework: ESP-IDF v6.1
- Browser scanning: ZXing, EAN-13
- Computer input: TinyUSB HID keyboard
- Local access: HTTPS panel and Wi-Fi setup portal

## Build and first use

1. Install ESP-IDF v6.1 and open its PowerShell environment.
2. Set a unique setup-network password in the file main/include/app_config.h. The checked-in value is a placeholder; do not use it as-is.
3. Create local HTTPS certificate files as described in CERTIFICATES.md. The certificate and private key files are intentionally not included in this repository.
4. Connect the ESP32-S2 Mini by USB data cable and run:

   ~~~powershell
   idf.py set-target esp32s2
   idf.py build
   idf.py -p COMx flash
   ~~~

   Replace COMx with the port shown for your board. For later updates, build an ESP32-S2 OTA image and upload it through the panel.

5. Connect your phone to the device setup Wi-Fi and open http://192.168.4.1/. Enter your home Wi-Fi details, then visit https://scanpro.local/ on that same Wi-Fi.

The browser camera requires a secure HTTPS context. Trust the locally generated root certificate on the phone before scanning.

## Security and generated files

- Do not commit Wi-Fi credentials, sdkconfig, local certificate profiles, private keys, build output, firmware binaries, or backup folders.
- Each device owner should generate and keep their own HTTPS certificate and private key. The project key used during local development is excluded.
- The setup Wi-Fi password in the public template is a placeholder; replace it before flashing.
- Do not expose the device to the public internet or configure port forwarding.

## License

This repository uses a source-available, non-commercial license. Personal,
educational, evaluation, and software-development use is free when it is not
commercial. Use in a commercial product, paid service, monetized distribution,
or for-profit business operation requires a separate written license in advance.
See [LICENSE](LICENSE) for the terms. This is not an OSI-approved open-source
license. The license does not grant rights to use the SCAN PRO or CMA names,
logos, or other branding.

---

# SCAN PRO — ESP32-S2 Mini Barkod Okuyucu

SCAN PRO, telefon kamerasıyla EAN-13 barkodlarını okur ve rakamları USB klavye olarak bilgisayara gönderir. Panel ve ilk Wi-Fi kurulum ekranı Türkçe ve İngilizce çalışır. Bu yazılım deneysel ve kişisel bir projedir.

## Kurulum özeti

- ESP-IDF v6.1 PowerShell ortamında projeyi açın.
- main/include/app_config.h içindeki kurulum ağı parolasını kendinize özel bir değerle değiştirin.
- Derlemeden önce CERTIFICATES.md yönergesine göre kendi HTTPS sertifikanızı ve özel anahtarınızı oluşturun. Kişisel sertifika dosyaları depoya eklenmez.
- ESP32-S2 Mini için idf.py set-target esp32s2, idf.py build ve idf.py -p COMx flash komutlarını kullanın.
- İlk Wi-Fi ayarı http://192.168.4.1/ üzerinden yapılır. Kamera için telefonda yerel HTTPS kök sertifikasına güven verilmelidir.

## Lisans

Bu depo kaynak kodu görünür, ticari olmayan özel bir lisansla sunulur. Ticari
olmayan bireysel, eğitim, değerlendirme ve yazılım geliştirme kullanımı
ücretsizdir. Ticari ürün, ücretli hizmet, gelir getiren dağıtım veya kâr amaçlı
işletme kullanımı için önceden ayrıca yazılı lisans alınmalıdır. Koşullar için
[LICENSE](LICENSE) dosyasına bakın. Bu lisans OSI onaylı açık kaynak lisansı
değildir. SCAN PRO ve CMA adı, logo ve marka hakları lisans kapsamında değildir.
