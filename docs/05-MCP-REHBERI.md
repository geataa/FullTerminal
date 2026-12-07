# FullTerminal MCP Sunucusu ve Entegrasyon Rehberi

FullTerminal, altyapınızdaki sistemleri (yerel kabuklar, WSL2 dağıtımları, Docker konteynerleri, Kubernetes kaynakları ve SSH sunucuları) tek merkezde toplayan ve AI ajanlarına (**Claude Desktop**, **Claude Code**, **Cursor**, **Antigravity**) açan yerel, **düşük token tüketen** bir Model Context Protocol (MCP) sunucusuna sahiptir.

---

## 1. Hızlı Başlangıç & İstemci Yapılandırması

FullTerminal MCP sunucusu `stdio` (standart girdi/çıktı) üzerinden satır başına bir JSON-RPC 2.0 mesajıyla haberleşir. Harici Python, Node.js veya ek çalışma zamanı gerektirmez; `FullTerminal.exe --mcp` (eş anlamlısı: `--mcp-stdio`) komutuyla pencere açmadan çalışır.

> **Önce etkinleştirin.** Sunucu varsayılan olarak **kapalıdır**. FullTerminal'de **Ayarlar > MCP** sayfasında
> "MCP sunucusunu etkinleştir" ve "stdio" kutularını işaretleyin. Kapalıyken sunucu `initialize`'a yine yanıt verir,
> ancak araç listesi boş döner ve her araç çağrısı `isError: true` ile
> "MCP sunucusu ayarlarda kapali (Ayarlar > MCP)" hatası verir.

### Claude Desktop / Cursor / Claude Code Yapılandırması (`mcpServers`)

Aşağıdaki bloğu istemcinizin `mcp.json` veya `claude_desktop_config.json` dosyasına ekleyin (Ayarlar > MCP sayfasındaki "Panoya kopyala" düğmesi aynı bloğu exe'nin gerçek yoluyla üretir):

```json
{
  "mcpServers": {
    "fullterminal": {
      "command": "C:\\Tools\\FullTerminal\\FullTerminal.exe",
      "args": ["--mcp"]
    }
  }
}
```

Sunucu; ayarları, host kasasını, Kubernetes YAML'larını ve döküm dosyalarını her zaman **exe'nin yanındaki** `portable_data` klasöründen okur. İstemcinin hangi çalışma dizininde başlattığı önemli değildir; GUI ile aynı envanter kullanılır.

### Streamable HTTP (2026-10-08)

Ayarlar > MCP içinde sunucuyu ve **Streamable HTTP** seçeneğini açın, **Üret** ile erişim token'ı oluşturun. Varsayılan adres `http://127.0.0.1:8787/mcp`; port değiştirilebilir. **HTTP yapılandırmasını kopyala** düğmesi mevcut adres ve token'ı içeren istemci yapılandırmasını üretir. Token en az 32 görünür ASCII karakteri olmalıdır; ayar dosyasına Windows kullanıcısına bağlı DPAPI korumasıyla yazılır.

```json
{
  "mcpServers": {
    "fullterminal": {
      "url": "http://127.0.0.1:8787/mcp",
      "headers": { "Authorization": "Bearer AYARLARDAN_KOPYALANAN_TOKEN" }
    }
  }
}
```

Bu bir yapılandırma örneğidir; gerçek token için uygulamadaki kopyalama düğmesini kullanın. GUI, HTTP sürecini otomatik başlatır ve tamamen kapanırken durdurur. Headless kullanım: `FullTerminal.exe --mcp-http` (önce ayarlarda etkinleştirilmelidir). Dolu port/başlatma hatası GUI'de bildirilir; headless süreç hata koduyla çıkar.

Sunucu yalnızca IPv4 loopback'e bağlanır. Bearer token, Host ve varsa Origin doğrulanır. POST istekleri JSON yanıtı alır; bildirimler HTTP 202 alır. GET/SSE aboneliği ve DELETE oturum yönetimi yoktur (405); sunucu stateless çalışır. Gövde sınırı 1 MiB, HTTP header sınırı 16 KiB'dir; batch HTTP istekleri kabul edilmez. İstekler sırayla işlenir. Taşıma, [MCP Streamable HTTP 2025-06-18'in JSON yanıt seçeneğini](https://modelcontextprotocol.io/specification/2025-06-18/basic/transports) uygular.

FullTerminal burada **MCP sunucusudur**. Harici MCP sunucularına bağlanan bir MCP istemcisi henüz yoktur.

---

## 2. Güvenlik Ayarları (Ayarlar > MCP)

Ayarlar **her istekte yeniden okunur**: GUI'de bir kutuyu değiştirdiğinizde sunucuyu yeniden başlatmak gerekmez. Araç listesi de ayarlara göre süzülür; istemcinin güncel listeyi görmesi için bağlantıyı yenileyin (Claude Code'da `/mcp`).

| Ayar | Varsayılan | Etkisi |
| :--- | :--- | :--- |
| MCP sunucusunu etkinleştir | Kapalı | Kapalıyken araç listesi boş, her çağrı hata. |
| stdio | Açık | Kapalıyken sunucu etkinleştirilmemiş gibi davranır. |
| Salt okunur mod | **Açık** | `ft_exec`, `ft_fs write`, `ft_vault add_host/remove_host` kapalı ve listeden gizli. Keyfi bir komutun salt okunur olduğu kanıtlanamayacağı için `ft_exec` her zaman yazma sayılır. |
| Her yazma işlemi için insan onayı | **Açık** | `ft_exec`, `ft_fs write` ve kasa değişikliklerinden önce Windows onay kutusu açılır (araç, sistem, komut/yol gösterilir; varsayılan düğme **Hayır**). "Hayır" çağrıyı `isError` ile reddeder. Onay beklenirken sunucu diğer istekleri bekletir. |
| Denetim izi tut | **Açık** | Her `tools/call` için `portable_data\mcp-audit.log` dosyasına bir satır yazılır (ayrıntı aşağıda). |
| ft_exec | Kapalı | `ft_exec` için gerekli (salt okunur mod da kapalı olmalı). |
| ft_fs | Kapalı | `ft_fs` için gerekli; `write` için ayrıca salt okunur mod kapalı olmalı. |
| Kubernetes hedefleri | Kapalı | `k8s:` hedeflerine `ft_exec`/`ft_fs` ile erişim için gerekli. |

`ft_systems`, `ft_vault` (salt okunur eylemler), `ft_snippet` (`list`/`get`), `ft_k8s` (`list`/`get_yaml`), `ft_tunnel` (`list`), `ft_db` (`list_profiles`/`test_connection`/`list_tables`/`describe_table`), `ft_pane_list`, `ft_pane_read`, `ft_pane_wait` ve `ft_session_record status` sunucu etkinken kullanılabilir; parola, özel anahtar ve kubeconfig token'ları asla döndürülmez. Tüm yazma işlemleri (host/kimlik/anahtar ekleme, snippet, K8s YAML, tünel, veritabanı profili/SQL, çalışma alanı sekmesi açma, panel bölme, girdi gönderme, swarm, kayıt) salt okunur mod kapalıyken çalışır ve insan onayı açıkken onay penceresi açar.

> **Canlı GUI Senkronizasyonu:** MCP üzerinden yapılan kasa, snippet, Kubernetes, tünel ve veritabanı değişiklikleri çalışma anında çalışan FullTerminal GUI penceresine IPC üzerinden otomatik olarak yansıtılır (çalışmayan GUI için pencere açılmaz).

### 16 Dilde Hazır AI Bağlantı Promptu & MCP `prompts/*`

FullTerminal aktif arayüz dilini (`en`, `tr`, `ru`, `uk`, `de`, `fr`, `es`, `it`, `pt`, `nl`, `pl`, `zh`, `ja`, `ko`, `ar`, `hi`) otomatik okuyarak yapay zeka ajanına yapıştırılmaya hazır tam bir bağlantı ve kullanım promptu üretir:
- **Arayüzden tek tıkla kopyalama:** **Ayarlar > MCP** veya **Sistemler & Hub** ekranındaki **AI Bağlantı Promptunu Kopyala** düğmesi aktif dilde yapılandırmayı (`stdio` ve açıksa `HTTP`), tüm araç yeteneklerini ve güvenlik durumunu panoya kopyalar (GUI önizlemesinde Bearer token maskelenir).
- **MCP Protokolü üzerinden:** `initialize` yanıtı seçili dilde `instructions` alanını içerir; ayrıca istemciler `prompts/list` ve `prompts/get` ile `ft_connect_guide`, `ft_setup_server`, `ft_setup_k8s` ve `ft_setup_database` promptlarını çekebilir (isteğe bağlı `language` parametresi desteklenir; hiçbir zaman gizli anahtar/token döndürülmez).

### Denetim izi biçimi

Sekmeyle ayrılmış tek satır:

```
2026-09-23T10:15:02Z	ft_exec	system=wsl:Ubuntu-24.04	allowed	exit=0	cmd=df -h
2026-09-23T10:15:40Z	ft_fs:write	system=local	denied	exit=-	path=C:\proj\a.txt bytes=120
```

Alanlar: UTC zaman, araç (ve eylem), sistem, `allowed`/`denied`, çıkış kodu (çalıştırılmadıysa `-`), komut veya yol. Dosya içeriği ayrıca loglanmaz; komut metninin kendisi hassas değer içerebilir. Her alan 500 bayta kısaltılır ve satır sonu/sekme boşluğa çevrilir. Dosya 5 MB'yi aşınca `mcp-audit.log.1` olarak saklanır.

---

## 3. Araç kapsamı ve çıktı bütçesi

İzinler açıkken **16 araç** ve **4 MCP prompt şablonu** sunulur. Dört temel altyapı aracına kapsamlı SSH kasa/anahtar yönetimi, snippet/YAML yönetimi, Kubernetes YAML & kubeconfig yöneticisi, SSH port yönlendirme tünelleri, yerel veritabanı & SQL araçları, çalışma alanı sekme/ekran kontrolü, panel araçları, swarm ve kayıt kontrolü eklenmiştir. Büyük çıktıların önizlemesi döner, tamamı yerel döküm dosyasına yazılır (bölüm 6). Şema/çıktı token tüketimi istemcinin tokenizer'ına ve isteğe bağlıdır; sabit bir token ya da gecikme garantisi yoktur.

---

## 4. Sistem Kimlikleri (`system`)

`ft_exec` ve `ft_fs` hedefi `system` parametresiyle alır. Geçerli değerler `ft_systems` çıktısındaki **ID** (veya **PATH**) sütunudur. Bilinmeyen bir kimlik hata verir; artık sessizce `ssh <kimlik>` olarak denenmez.

| Kimlik | Nerede, nasıl çalışır |
| :--- | :--- |
| `local` (varsayılan), `powershell` | Windows PowerShell 5.1 (`-NoProfile -NonInteractive -Command`), çıktı UTF-8 |
| `pwsh` | PowerShell 7 (kuruluysa) |
| `cmd` | `cmd.exe /d /s /c` |
| `gitbash`, `msys2` | Profilin `bash.exe -lc` (istemcinin çalışma dizininde) |
| `nu` | `nu.exe -c` |
| `wsl:<dağıtım>` | `wsl.exe -d <dağıtım> --exec sh -c` (varsayılan kabuk komutu ikinci kez yorumlamaz) |
| `docker:<container>` | `docker.exe exec -i <container> sh -c` |
| `k8s:<namespace>/<ad>` (Pod), `k8s:<namespace>/<tür>/<ad>` | `kubectl.exe exec -i -n <ns> <ad> -- sh -c`. İş yüklerinin kimliği `ft_systems`'teki gibi türü içerir (`deploy`, `sts`, `ds`, `rs`, `job`, ör. `k8s:payments/deploy/api`); tür verilmezse YAML'dan bulunur (aynı adda Pod öncelikli). Kubernetes ayarlarında otomatik ortam açıksa uygulamaya eklenen kubeconfig'ler `KUBECONFIG` olarak verilir. |
| SSH host ID'si, etiketi, adresi veya `/ssh/...` yolu | Kasadaki host ayarlarıyla (port, kullanıcı, anahtar, atlama sunucusu) `ssh.exe -o BatchMode=yes -o ConnectTimeout=10 ... --`. BatchMode nedeniyle parola sorulamaz: anahtar veya ssh-agent gerekir. |
| `ssh:kullanici@host` veya `kullanici@host` | Kasada olmayan bir host'a doğrudan ssh |

`-` ile başlayan ya da boşluk/tırnak içeren dağıtım, container, pod ve host adları reddedilir (ssh/docker/kubectl'e seçenek olarak sızmasın diye). Komutlar her katmanda doğru tırnaklanır; `"C:\Program Files"` gibi tırnaklı yollar, sondaki ters bölü ve `$1` gibi kabuk ifadeleri bozulmadan hedefe ulaşır.

---

## 5. Araç Referansı (Tools)

Başarısız her çağrı (`çıkış kodu ≠ 0`, bulunamayan dosya, eksik parametre, reddedilen izin) `isError: true` ve açıklayıcı bir metinle döner.

### 1. `ft_systems`
Sistemdeki çalışma ortamlarını (yerel kabuklar, WSL2 dağıtımları, Docker konteynerleri, Kubernetes kaynakları ve SSH sunucuları) kompakt bir tabloda listeler.
- **Parametreler:**
  - `filter` *(opsiyonel)*: ID, ad veya yolda aranan metin (ör. `docker`, `ubuntu`, `prod`).
  - `type` *(opsiyonel)*: `all`, `local`, `wsl`, `docker`, `ssh`, `k8s`.

### 2. `ft_exec`
Belirtilen hedef sistemde komut veya script çalıştırır. **ft_exec** izni ve salt okunur modun kapalı olması gerekir.
- **Parametreler:**
  - `system` *(varsayılan: `local`)*: Bkz. bölüm 4.
  - `command` *(zorunlu)*: Çalıştırılacak komut (yerelde PowerShell, WSL/Docker/K8s'te `sh`, SSH'ta uzak giriş kabuğu).
  - `timeout_ms` *(varsayılan: `15000`, en çok `600000`)*: Süre dolunca **tüm süreç ağacı** (Job nesnesi) sonlandırılır, çıktıya `[timeout after N ms - process tree killed]` eklenir ve çıkış kodu `124` olur. Uzun süren bir komut sunucuyu artık kilitlemez.
  - `max_lines` *(varsayılan: `50`)*: Context Budget Guard devreye girmeden önceki azami satır sınırı.
- Çıktı en fazla 5 MB okunur. Yerel Windows araçlarının OEM kod sayfasındaki (tr-TR: 857) çıktısı UTF-8'e çevrilir; protokol satırı her zaman geçerli UTF-8'dir.

### 3. `ft_fs`
SFTP kurulu olmayan ortamlarda bile çalışan sanal dosya sistemi köprüsü. **ft_fs** izni gerekir.
- **Parametreler:**
  - `system` *(varsayılan: `local`)*: Hedef sistem kimliği.
  - `action` *(zorunlu)*: `list` (dizin listesi), `read` (metin dosyası oku), `write` (dosya yaz; salt okunur modda kapalı), `info` (dosya bilgisi).
  - `path` *(zorunlu)*: Dosya veya dizin yolu.
  - `content` *(opsiyonel)*: `write` işlemi için içerik.
  - `offset_lines` *(opsiyonel)*: `read` için başlangıç satırı (parçalı okuma).
  - `limit_lines` *(varsayılan: `50`)*: Okunacak/listelenecek azami satır sayısı.
- Yerel hedeflerde (PowerShell, cmd, Git Bash, MSYS2, Nushell) işlemler doğrudan Win32 ile yapılır. `read`; BOM'lu UTF-8, UTF-16 (PowerShell `Out-File`) ve ANSI (1254) dosyaları UTF-8'e çevirir, ikili dosyaları reddeder.
- Uzak hedeflerde (WSL, Docker, K8s, SSH) `sh`, `ls`, `tail`, `head`, `stat`, `cat` kullanılır (BusyBox/Alpine ile uyumlu). Yollar tek tırnakla kaçışlanır; `'` içeren adlar da güvenle çalışır. `write` içeriği komut satırına gömülmez, çocuğun stdin'inden akar: boyut sınırı yoktur ve ikili içerik bozulmaz.

### 4. `ft_vault`
Bağlantı kasasındaki SSH hostlarını, keychain kimliklerini, üretilen SSH anahtarlarını ve `known_hosts` kayıtlarını yönetir. Parola, passphrase ve özel anahtar içeriği **asla döndürülmez** (yalnızca yazılabilir, OS kasasında DPAPI/şifreli saklanır).
- **Salt okunur eylemler:**
  - `list` *(opsiyonel `filter`, `group`)*: SSH hostlarını ve keychain kimliklerini özetler.
  - `get_host` (`id`): Tek bir hostun tüm meta verilerini (etiket, port, auth, grup, etiketler, jump host, notlar) gösterir.
  - `list_known_hosts` *(opsiyonel `filter`)*: OpenSSH `known_hosts` girdilerini ve SHA256 parmak izlerini listeler.
- **Yazma eylemleri** *(salt okunur modda kapalı, onay ister, çalışan GUI'yi canlı senkronize eder)*:
  - `add_host`, `update_host`, `remove_host`: `label`, `address`, `port`, `username`, `auth` (`password`/`key`/`agent`), `password`, `clear_password`, `key_path`, `public_key_path`, `cert_path`, `identity_id`, `group`, `tags`, `jump_host`, `notes`, `production`, `accent`.
  - `add_identity`, `update_identity`, `remove_identity`: Keychain kimlik yönetimi.
  - `generate_key`: `portable_data\keys` altında Ed25519 / RSA-4096 / ECDSA-256 SSH anahtar çifti üretir, isteğe bağlı otomatik kimlik ekler ve yalnızca `.pub` genel anahtarı döner.
  - `remove_known_host`, `import_ssh_config`: `known_hosts` kaydı silme ve `~/.ssh` anahtar/config içe aktarımı.

### 5. `ft_snippet`
Yeniden kullanılabilir kısayol komutlarını ve Kubernetes YAML şablonlarını yönetir.
- **Eylemler:**
  - `list` *(opsiyonel `category`, `search`, `include_builtin`)*, `get` (`id`).
  - `add`, `update`, `remove` *(yalnızca özel snippet'ler)*, `export_yaml` (`portable_data\k8s` klasörüne YAML aktarır ve `K8sManager`'ı yeniler).

### 6. `ft_k8s`
`portable_data\k8s` altındaki Kubernetes YAML manifestlerini, kubeconfig dosyalarını ve cluster/context seçimini yönetir.
- **Eylemler:**
  - `list`: Yüklü YAML dosyalarını, kubeconfig/context özetlerini ve keşfedilen K8s kaynaklarını listeler.
  - `get_yaml` (`filename`): Manifest YAML içeriğini Context Budget Guard ile okur (kubeconfig dosyalarının gizli token/anahtarları güvenlik için **maskelenir**).
  - `add_yaml` (`filename`, `content`, `overwrite`), `import_file` (`file_path`), `remove_yaml` (`filename`).
  - `set_active_kubeconfig`, `set_active_context`, `export_inventory`, `push_kubeconfig` (açık terminallere `KUBECONFIG` aktarır; `ft_exec` izni gerekir).

### 7. `ft_tunnel`
SSH port yönlendirme kurallarını (`-L` yerel, `-R` uzak, `-D` dinamik SOCKS5) yönetir.
- **Eylemler:**
  - `list`: Kayıtlı tünelleri ve GUI açıksa canlı PID/çalışma durumunu gösterir.
  - `add` (`name`, `host`, `type`, `local_port`, `remote_host`, `remote_port`, `auto_start`), `remove` (`id`), `start` (`id`, `ft_exec` izni gerekir), `stop` (`id`).

### 8. `ft_db`
Yerel gömülü veritabanı profillerini (**SQLite**, **PostgreSQL**, **MySQL/MariaDB**, **SQL Server**, **Oracle**, **ODBC**) ve SQL sorgularını yönetir.
- **Salt okunur eylemler:** `list_profiles`, `test_connection` (`id`), `list_tables` (`id`, `filter`), `describe_table` (`id`, `table`, `schema`, `catalog`). Parolalar döndürülmez.
- **Yazma / Sorgu eylemleri:** `add_profile`, `update_profile`, `remove_profile`, `query` (`id`, `sql`, `row_limit`; `ft_exec` izni ve onay gerekir, sonuçlar Context Budget Guard ile sınırlandırılır).

### 9. `ft_workspace`
Çalışan FullTerminal GUI içinde sekme açma ve ekran geçişi sağlar.
- **Eylemler:**
  - `open_tab` (`kind`: `shell`, `ssh`, `sftp`, `k8s`, `database`; isteğe bağlı `host`, `profile`, `system`, `command`).
  - `focus_pane` (`tab_id`, `pane_id`), `navigate` (`view`: `terminal`, `hosts`, `sftp`, `identities`, `tunnels`, `snippets`, `known_hosts`, `logs`, `settings`, `databases`).

### 10–16. Görsel panel, swarm ve kayıt araçları

| Araç | İşlev |
| --- | --- |
| `ft_pane_list` | Açık sekmeler/paneller, geometri, odak ve ajan durumları |
| `ft_pane_split` | Hedef sekmede yeni panel; profil/sistem ve başlangıç komutu |
| `ft_pane_prompt` | Hedef panele komut veya tuş girdisi |
| `ft_pane_read` | Panel çıktısı ve ajan durumu |
| `ft_pane_wait` | Hedef panel durumunu zaman aşımıyla bekleme |
| `ft_swarm_spawn` | Hazır çok panelli çalışma alanı oluşturma |
| `ft_session_record` | Panel kaydını başlatma/durdurma/durum; `action: start/stop/status` |

Güncel parametreler `tools/list` şemasında bulunur. GUI köprüsü aynı exe yolundan çalışan pencereye IPC ile bağlanır; salt panel/tünel başlatma/workspace araçları gerekirse GUI'yi başlatırken, kasa/snippet/K8s/DB canlı senkronizasyonu yalnızca GUI zaten açıksa günceller. Köprü yanıtı 4 MiB ile sınırlıdır; yanıt vermeyen GUI için 10 saniyelik mesaj zaman aşımı uygulanır. `ft_terminal` eski uyumluluk yönlendirmesidir.

---

## 6. Context Budget Guard Çalışma Mantığı

Bir komut veya dosya okuma çıktısı satır sınırını (`max_lines`/`limit_lines`, varsayılan **50**) veya karakter bütçesini (`ft_exec` için **2.500**, `ft_fs read` için 3.000, `list` için 4.000) aştığında:
1. Çıktının tamamı exe'nin yanındaki `portable_data\scratch\dump_<zaman>_<kod>.txt` dosyasına kaydedilir. Dosya yazılamazsa model buna göre bilgilendirilir.
2. AI modeline yalnızca en fazla **35 satırlık** ve karakter bütçesini aşmayan bir önizleme döner; tek satırlık dev bir dosya (ör. minify edilmiş JS) da bütçeyi aşamaz, uzun satır kesilip `[line truncated, N bytes total]` notu eklenir.
3. Model token kotasını tüketmez; dilerse `ft_fs` üzerinden `offset_lines` ile ilgilendiği satırları okuyabilir.

---

## 7. Protokol Notları

- stdio protokol sürümü: `2024-11-05`; satır başına JSON, batch destekli. HTTP initialize yanıtı: `2025-06-18`; HTTP sürüm başlığında `2025-03-26` veya `2025-06-18` kabul edilir, HTTP batch desteklenmez.
- `id` taşımayan her mesaj bildirimdir (`notifications/initialized`, `notifications/cancelled` ...) ve yanıtlanmaz.
- Ayrıştırılamayan satır `-32700 Parse error` (id: null), geçersiz istek `-32600`, bilinmeyen metot `-32601`, geçersiz `tools/call` parametreleri `-32602` ile yanıtlanır. Yarım kalmış bir satır asla kısmen çalıştırılmaz.
- Sayı taşmaları, derin iç içe diziler (256 seviye sınırı) veya bir araçta oluşan beklenmedik bir hata oturumu sonlandırmaz; `-32603 Internal error` döner.
