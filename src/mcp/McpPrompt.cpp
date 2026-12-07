#include "mcp/McpPrompt.h"
#include "core/Platform.h"
#include "core/Utf8.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cwctype>
#include <sstream>

#if !defined(_WIN32)
#include <cstdlib>
#include <unistd.h>
#endif

namespace ft {
namespace {

constexpr size_t kLangCount = 16;

size_t LangIndex(LangId lang) {
    const int idx = static_cast<int>(lang);
    return (idx >= 0 && idx < static_cast<int>(kLangCount)) ? static_cast<size_t>(idx) : 0u;
}

std::wstring CurrentExePath() {
#if defined(_WIN32)
    wchar_t buf[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len > 0 && len < std::size(buf)) {
        return std::wstring(buf, len);
    }
    return L"FullTerminal.exe";
#else
    if (const char* appimage = getenv("APPIMAGE"); appimage && *appimage) {
        return Utf8ToWide(appimage);
    }
    char buf[4096]{};
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        return Utf8ToWide(std::string(buf, static_cast<size_t>(n)));
    }
    return L"fullterminal";
#endif
}

std::string EscapeJsonContent(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7F) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
                break;
        }
    }
    return out;
}

struct PromptLocalePack {
    McpPromptUiStrings ui;
    const wchar_t* intro;
    const wchar_t* configHeading;
    const wchar_t* stdioLabel;
    const wchar_t* httpLabel;
    const wchar_t* capabilitiesHeading;
    const wchar_t* capSystems;
    const wchar_t* capVault;
    const wchar_t* capSnippet;
    const wchar_t* capK8s;
    const wchar_t* capTunnel;
    const wchar_t* capDb;
    const wchar_t* capWorkspace;
    const wchar_t* capPanes;
    const wchar_t* capExecFs;
    const wchar_t* statusHeading;
    const wchar_t* statusServer;
    const wchar_t* statusMode;
    const wchar_t* statusReadOnly;
    const wchar_t* statusWritable;
    const wchar_t* statusApproval;
    const wchar_t* statusPermRun;
    const wchar_t* statusPermFiles;
    const wchar_t* statusPermK8s;
    const wchar_t* onWord;
    const wchar_t* offWord;
    const wchar_t* rulesHeading;
    const wchar_t* rulesBody;
    const wchar_t* initInstructions;
    const wchar_t* descConnectGuide;
    const wchar_t* descSetupServer;
    const wchar_t* descSetupK8s;
    const wchar_t* descSetupDb;
    const wchar_t* setupServerBody;
    const wchar_t* setupK8sBody;
    const wchar_t* setupDbBody;
};

const std::array<PromptLocalePack, kLangCount>& LocalePacks() {
    static const std::array<PromptLocalePack, kLangCount> packs = {{
        // 0: English (en)
        {
            {
                L"AI CONNECTION PROMPT",
                L"Copy this prompt in the active UI language and paste it into Claude, Cursor, Codex, or Antigravity to connect and configure FullTerminal.",
                L"Copy AI Connection Prompt",
                L"AI connection prompt copied!",
                L"Copy AI Prompt"
            },
            L"You are connected to FullTerminal via Model Context Protocol (MCP). Use these tools to inspect environments and configure SSH servers, shortcut commands, Kubernetes YAML manifests, SSH tunnels, databases, and visual terminal panes directly inside FullTerminal.",
            L"MCP Client Configuration (mcpServers):",
            L"stdio transport:",
            L"Streamable HTTP transport:",
            L"Available MCP Capabilities:",
            L"- ft_systems: Discover local shells, WSL2 distros, Docker containers, Kubernetes pods/workloads, and saved SSH hosts.",
            L"- ft_vault: List, add, update, and remove SSH hosts and keychain identities; generate SSH keys (generate_key), import ~/.ssh config, and manage known_hosts.",
            L"- ft_snippet: Save, update, list, delete, and export reusable command shortcuts and Kubernetes YAML snippets.",
            L"- ft_k8s: Import/add Kubernetes YAML manifests & kubeconfigs, switch active kubeconfig/context, push KUBECONFIG to terminals, or export inventory YAML.",
            L"- ft_tunnel: Create, remove, start, stop, and check SSH port-forwarding tunnels (local -L, remote -R, dynamic SOCKS5 -D).",
            L"- ft_db: Manage SQLite, PostgreSQL, MySQL/MariaDB, SQL Server, and ODBC profiles; test connections, list/describe tables, and run SQL queries.",
            L"- ft_workspace: Open SSH, SFTP, Kubernetes, Database, or local shell tabs in the running GUI and navigate views.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: List, split, prompt, read, wait on visual panes, launch multi-pane swarm grids, and record sessions.",
            L"- ft_exec / ft_fs: Run commands and read/write files across local, WSL, Docker, Kubernetes, and SSH targets.",
            L"Current FullTerminal MCP Settings:",
            L"Server",
            L"Mode",
            L"Read-only",
            L"Read/Write",
            L"Human Approval",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"ON",
            L"OFF",
            L"Workflow & Security Rules:",
            L"1. When setting up a new server, shortcut, K8s YAML/kubeconfig, tunnel, or database, register it directly into FullTerminal using the MCP tools.\n"
            L"2. Read-only mode blocks write operations; human approval shows a confirmation dialog for writes when enabled.\n"
            L"3. Never echo passwords, passphrases, private keys, kubeconfig tokens, or MCP Bearer tokens back to the user.",
            L"FullTerminal MCP exposes 16 tools for systems discovery, SSH Vault & keygen, shortcut/YAML snippets, Kubernetes manifests/kubeconfigs, SSH tunnels, native SQL databases, visual pane orchestration, and remote exec/fs. Register configured resources directly in FullTerminal and never leak secrets.",
            L"Localized AI onboarding prompt with FullTerminal MCP client configuration and tool guide.",
            L"Workflow guide to provision a new server in FullTerminal (SSH keygen, vault host, optional tunnel/snippets, GUI tab).",
            L"Workflow guide to import Kubernetes YAML/kubeconfigs, switch context, and push KUBECONFIG to terminals.",
            L"Workflow guide to configure a native database profile, inspect schema, run SQL, and open the DB workspace."
            ,
            L"Provision the server in FullTerminal:\n1. Use `ft_vault` (`generate_key` or existing identity) and `add_host` to save label, address, port, username, auth, jump_host, group, and tags.\n2. Add useful diagnostic shortcuts with `ft_snippet` (`add`) or port forwards with `ft_tunnel` (`add`).\n3. Open an SSH or SFTP tab in the GUI using `ft_workspace` (`open_tab`). Never print passwords or private keys.",
            L"Configure Kubernetes in FullTerminal:\n1. Use `ft_k8s` (`add_yaml` or `import_file`) to add YAML manifests or kubeconfig files.\n2. Switch cluster/context using `ft_k8s` (`set_active_kubeconfig` / `set_active_context`).\n3. Push `KUBECONFIG` into open terminals with `ft_k8s` (`push_kubeconfig`) or save reusable manifests with `ft_snippet` (`add` + `export_yaml`).",
            L"Configure a database workspace in FullTerminal:\n1. Register the profile with `ft_db` (`add_profile`: engine, host, port, database, user, tls).\n2. Verify connectivity via `ft_db` (`test_connection`), inspect tables (`list_tables`, `describe_table`), or run queries (`query`).\n3. Open the visual SQL workspace tab with `ft_workspace` (`open_tab`, `kind: \"database\"`). Never echo database passwords."
        },
        // 1: Türkçe (tr)
        {
            {
                L"AI BAĞLANTI PROMPTU",
                L"Bu promptu aktif arayüz dilinde kopyalayıp Claude, Cursor, Codex veya Antigravity'ye yapıştırarak FullTerminal'e bağlanmasını sağlayabilirsin.",
                L"AI Bağlantı Promptunu Kopyala",
                L"AI bağlantı promptu kopyalandı!",
                L"AI Promptu Kopyala"
            },
            L"FullTerminal MCP sunucusuna bağlısın. Bu araçları kullanarak hem ortamları inceleyebilir hem de yeni SSH sunucuları, kısayol komutları, Kubernetes YAML manifestleri, SSH tünelleri, veritabanı profilleri ve görsel terminal panellerini doğrudan FullTerminal içine kaydedip yönetebilirsin.",
            L"MCP İstemci Yapılandırması (mcpServers):",
            L"stdio taşıması:",
            L"Streamable HTTP taşıması:",
            L"Kullanılabilir MCP Yetenekleri:",
            L"- ft_systems: Yerel kabukları, WSL2 dağıtımlarını, Docker konteynerlerini, Kubernetes pod/iş yüklerini ve kayıtlı SSH sunucularını listeler.",
            L"- ft_vault: SSH sunucularını ve kimliklerini (identity) listeler, ekler, günceller, siler; SSH anahtarı üretir (generate_key), ~/.ssh içe aktarır ve known_hosts yönetir.",
            L"- ft_snippet: Tekrar kullanılabilir kısayol komutları ve Kubernetes YAML snippet'leri ekler, günceller, siler ve k8s klasörüne aktarır.",
            L"- ft_k8s: Kubernetes YAML manifestleri ve kubeconfig dosyaları ekler, aktif kubeconfig/context değiştirir, açık terminallere KUBECONFIG gönderir veya envanteri YAML olarak dışa aktarır.",
            L"- ft_tunnel: SSH port yönlendirme tünelleri (-L yerel, -R uzak, -D dinamik SOCKS5) oluşturur, siler, başlatır, durdurur ve durumunu sorgular.",
            L"- ft_db: SQLite, PostgreSQL, MySQL/MariaDB, SQL Server ve ODBC bağlantı profillerini yönetir; bağlantı test eder, tabloları listeler/inceler ve SQL sorgusu çalıştırır.",
            L"- ft_workspace: Çalışan FullTerminal GUI içinde SSH, SFTP, Kubernetes, Veritabanı veya yerel kabuk sekmesi açar ve ekranlar arası geçiş yapar.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Terminal panellerini listeler, böler, komut gönderir, ekran okur, ajan bekler, swarm düzeni açar ve oturum kaydeder.",
            L"- ft_exec / ft_fs: Yerel, WSL, Docker, Kubernetes ve SSH hedeflerinde komut çalıştırır ve dosya okuyup yazar.",
            L"Mevcut FullTerminal MCP Ayarları:",
            L"Sunucu",
            L"Mod",
            L"Salt okunur",
            L"Okuma / Yazma",
            L"İnsan Onayı",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"AÇIK",
            L"KAPALI",
            L"Çalışma ve Güvenlik Kuralları:",
            L"1. Yeni bir sunucu kurduğunda, kısayol komutu, Kubernetes YAML/kubeconfig, SSH tüneli veya veritabanı ayarladığında bunları doğrudan MCP araçlarıyla FullTerminal'e kaydet.\n"
            L"2. Salt okunur mod yazma işlemlerini engeller; insan onayı açıkken her yazma işleminden önce kullanıcıya onay penceresi gösterilir.\n"
            L"3. Parolaları, anahtar parolalarını, özel anahtarları, kubeconfig token'larını veya MCP Bearer token'ını asla kullanıcıya geri yazdırma.",
            L"FullTerminal MCP; sistem keşfi, SSH Kasa & anahtar üretimi, kısayol/YAML snippet'leri, Kubernetes manifest/kubeconfig yönetimi, SSH tünelleri, veritabanı SQL workspace, görsel panel orkestrasyonu ve uzak komut/dosya araçları sunar. Yeni kurduğun sunucu ve kaynakları doğrudan FullTerminal'e kaydet, gizli bilgileri asla ekrana basma.",
            L"FullTerminal MCP istemci yapılandırması ve araç rehberini içeren seçili dilde AI bağlantı promptu.",
            L"FullTerminal'e yeni sunucu kurulumu iş akışı (SSH anahtarı üretme, kasaya host ekleme, tünel/kısayol ekleme, GUI sekmesi açma).",
            L"Kubernetes YAML/kubeconfig ekleme, context değiştirme ve terminallere KUBECONFIG aktarma iş akışı.",
            L"Veritabanı profili ekleme, şema inceleme, SQL çalıştırma ve veritabanı sekmesi açma iş akışı.",
            L"Sunucuyu FullTerminal içine hazırla:\n1. `ft_vault` (`generate_key` veya mevcut kimlik) ve `add_host` ile etiket, adres, port, kullanıcı adı, auth, jump_host, grup ve etiketleri kaydet.\n2. Faydalı yönetim kısayollarını `ft_snippet` (`add`) ile, port yönlendirmelerini `ft_tunnel` (`add`) ile ekle.\n3. `ft_workspace` (`open_tab`) ile GUI'de SSH veya SFTP sekmesi aç. Parola veya özel anahtar içeriğini asla yazdırma.",
            L"FullTerminal içinde Kubernetes yapılandır:\n1. `ft_k8s` (`add_yaml` veya `import_file`) ile YAML manifesti veya kubeconfig dosyası ekle.\n2. `ft_k8s` (`set_active_kubeconfig` / `set_active_context`) ile aktif cluster ve context'i seç.\n3. `ft_k8s` (`push_kubeconfig`) ile açık terminallere KUBECONFIG aktar veya `ft_snippet` (`add` + `export_yaml`) ile kalıcı YAML snippet oluştur.",
            L"FullTerminal içinde veritabanı çalışma alanı kur:\n1. `ft_db` (`add_profile`: engine, host, port, database, user, tls) ile bağlantı profilini kaydet.\n2. `ft_db` (`test_connection`) ile bağlantıyı doğrula, `list_tables`/`describe_table` ile şemayı incele veya `query` ile SQL çalıştır.\n3. `ft_workspace` (`open_tab`, `kind: \"database\"`) ile görsel SQL sekmesini aç. Parolaları asla ekrana yazdırma."
        },
        // 2: Русский (ru)
        {
            {
                L"ПРОМПТ ПОДКЛЮЧЕНИЯ AI",
                L"Скопируйте этот промпт на выбранном языке интерфейса и вставьте в Claude, Cursor, Codex или Antigravity для подключения и настройки FullTerminal.",
                L"Копировать промпт подключения AI",
                L"Промпт подключения AI скопирован!",
                L"Копировать AI-промпт"
            },
            L"Вы подключены к серверу MCP FullTerminal. Используйте эти инструменты для анализа сред и прямой настройки SSH-серверов, быстрых команд, YAML-манифестов Kubernetes, SSH-туннелей, баз данных и панелей терминала в FullTerminal.",
            L"Конфигурация MCP-клиента (mcpServers):",
            L"Транспорт stdio:",
            L"Транспорт Streamable HTTP:",
            L"Доступные возможности MCP:",
            L"- ft_systems: Просмотр локальных оболочек, WSL2, контейнеров Docker, подов Kubernetes и сохранённых SSH-хостов.",
            L"- ft_vault: Просмотр, добавление, обновление и удаление SSH-хостов и учётных данных; генерация SSH-ключей (generate_key), импорт ~/.ssh и управление known_hosts.",
            L"- ft_snippet: Сохранение, обновление, удаление и экспорт быстрых команд и YAML-сниппетов Kubernetes.",
            L"- ft_k8s: Добавление и импорт YAML/kubeconfig Kubernetes, переключение контекста, отправка KUBECONFIG в терминалы и экспорт инфраструктуры.",
            L"- ft_tunnel: Создание, удаление, запуск, остановка и проверка SSH-туннелей (-L, -R, -D SOCKS5).",
            L"- ft_db: Управление профилями SQLite, PostgreSQL, MySQL, SQL Server и ODBC; тест подключения, просмотр таблиц и выполнение SQL-запросов.",
            L"- ft_workspace: Открытие вкладок SSH, SFTP, Kubernetes, БД или локальной оболочки в GUI и переключение экранов.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Управление панелями терминала, чтение вывода, ожидание агентов, swarm-сетки и запись сеансов.",
            L"- ft_exec / ft_fs: Выполнение команд и работа с файлами в local, WSL, Docker, Kubernetes и SSH.",
            L"Текущие настройки MCP FullTerminal:",
            L"Сервер",
            L"Режим",
            L"Только чтение",
            L"Чтение и запись",
            L"Подтверждение человеком",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"ВКЛ",
            L"ВЫКЛ",
            L"Правила работы и безопасности:",
            L"1. При настройке нового сервера, быстрой команды, K8s YAML/kubeconfig, туннеля или БД сохраняйте их напрямую в FullTerminal через MCP.\n"
            L"2. Режим «только чтение» блокирует запись; при включённом подтверждении для записи открывается диалог подтверждения.\n"
            L"3. Никогда не выводите пароли, парольные фразы, приватные ключи, токены kubeconfig или MCP Bearer-токен в ответ пользователю.",
            L"FullTerminal MCP предоставляет 16 инструментов для обзора систем, SSH Vault и генерации ключей, сниппетов, Kubernetes YAML/kubeconfig, SSH-туннелей, SQL БД, панелей GUI и exec/fs. Сохраняйте создаваемые ресурсы в FullTerminal и не раскрывайте секреты.",
            L"Промпт подключения AI с конфигурацией MCP-клиента FullTerminal и руководством по инструментам.",
            L"Сценарий настройки нового SSH-сервера в FullTerminal (ключ, хост, сниппет/туннель, вкладка GUI).",
            L"Сценарий импорта Kubernetes YAML/kubeconfig, смены контекста и передачи KUBECONFIG в терминалы.",
            L"Сценарий добавления профиля БД, проверки схемы, выполнения SQL и открытия вкладки БД.",
            L"Настройте сервер в FullTerminal:\n1. Создайте ключ через `ft_vault` (`generate_key`) и сохраните хост через `add_host`.\n2. Добавьте команды через `ft_snippet` (`add`) и проброс портов через `ft_tunnel` (`add`).\n3. Откройте вкладку SSH/SFTP через `ft_workspace` (`open_tab`). Не выводите секреты.",
            L"Настройте Kubernetes в FullTerminal:\n1. Добавьте манифесты или kubeconfig через `ft_k8s` (`add_yaml` / `import_file`).\n2. Переключите кластер/контекст через `set_active_kubeconfig` / `set_active_context`.\n3. Передайте `KUBECONFIG` в терминалы через `push_kubeconfig`.",
            L"Настройте базу данных в FullTerminal:\n1. Сохраните профиль через `ft_db` (`add_profile`).\n2. Проверьте связь (`test_connection`), изучите таблицы (`list_tables`, `describe_table`) или выполните SQL (`query`).\n3. Откройте вкладку БД через `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 3: Українська (uk)
        {
            {
                L"ПРОМПТ ПІДКЛЮЧЕННЯ AI",
                L"Скопіюйте цей промпт поточною мовою інтерфейсу та вставте в Claude, Cursor, Codex або Antigravity для підключення до FullTerminal.",
                L"Копіювати промпт підключення AI",
                L"Промпт підключення AI скопійовано!",
                L"Копіювати AI-промпт"
            },
            L"Ви підключені до MCP-сервера FullTerminal. Використовуйте ці інструменти для огляду систем та прямого налаштування SSH-серверів, швидких команд, YAML-маніфестів Kubernetes, SSH-тунелів, баз даних і панелей термінала в FullTerminal.",
            L"Конфігурація MCP-клієнта (mcpServers):",
            L"Транспорт stdio:",
            L"Транспорт Streamable HTTP:",
            L"Доступні можливості MCP:",
            L"- ft_systems: Перегляд локальних оболонок, WSL2, контейнерів Docker, подів Kubernetes і збережених SSH-хостів.",
            L"- ft_vault: Перегляд, додавання, оновлення й видалення SSH-хостів та облікових даних; генерація SSH-ключів (generate_key), імпорт ~/.ssh та known_hosts.",
            L"- ft_snippet: Збереження, редагування, видалення та експорт командних шорткатів і YAML-сніпетів Kubernetes.",
            L"- ft_k8s: Додавання/імпорт YAML та kubeconfig Kubernetes, перемикання контексту, передача KUBECONFIG у термінали й експорт інфраструктури.",
            L"- ft_tunnel: Створення, видалення, запуск, зупинка та перевірка SSH-тунелів (-L, -R, -D SOCKS5).",
            L"- ft_db: Керування профілями SQLite, PostgreSQL, MySQL, SQL Server і ODBC; тест з'єднання, таблиці та SQL-запити.",
            L"- ft_workspace: Відкриття вкладок SSH, SFTP, Kubernetes, БД або локального термінала в GUI та перехід між екранами.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Керування панелями термінала, читання екрана, очікування агентів, swarm-макети й запис сеансів.",
            L"- ft_exec / ft_fs: Виконання команд і робота з файлами у local, WSL, Docker, Kubernetes та SSH.",
            L"Поточні налаштування MCP FullTerminal:",
            L"Сервер",
            L"Режим",
            L"Лише читання",
            L"Читання та запис",
            L"Підтвердження людиною",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"УВІМК",
            L"ВИМК",
            L"Правила роботи та безпеки:",
            L"1. Під час налаштування нового сервера, шорткату, K8s YAML/kubeconfig, тунелю або БД реєструйте їх одразу в FullTerminal через MCP.\n"
            L"2. Режим «лише читання» блокує зміни; за увімкненого підтвердження кожен запис потребує згоди користувача.\n"
            L"3. Ніколи не виводьте паролі, парольні фрази, приватні ключі, токени kubeconfig або MCP Bearer-токен користувачу.",
            L"FullTerminal MCP надає 16 інструментів для виявлення систем, SSH Vault і keygen, сніпетів, Kubernetes YAML/kubeconfig, SSH-тунелів, SQL БД, панелей GUI та exec/fs. Реєструйте налаштовані ресурси безпосередньо у FullTerminal і не розкривайте секрети.",
            L"Локалізований промпт підключення AI з конфігурацією MCP FullTerminal та довідкою інструментів.",
            L"Інструкція з налаштування нового SSH-сервера у FullTerminal (генерація ключа, хост, сніпет/тунель, вкладка GUI).",
            L"Інструкція з додавання Kubernetes YAML/kubeconfig, зміни контексту та оновлення KUBECONFIG у терміналах.",
            L"Інструкція зі створення профілю БД, перегляду схеми, виконання SQL та відкриття робочої вкладки БД.",
            L"Налаштуйте сервер у FullTerminal:\n1. Згенеруйте ключ через `ft_vault` (`generate_key`) і додайте хост через `add_host`.\n2. Збережіть корисні команди в `ft_snippet` (`add`) та тунелі в `ft_tunnel` (`add`).\n3. Відкрийте вкладку SSH/SFTP через `ft_workspace` (`open_tab`). Не виводьте паролі чи ключі.",
            L"Налаштуйте Kubernetes у FullTerminal:\n1. Додайте маніфести або kubeconfig через `ft_k8s` (`add_yaml` / `import_file`).\n2. Оберіть кластер/контекст через `set_active_kubeconfig` / `set_active_context`.\n3. Надішліть `KUBECONFIG` у термінали через `push_kubeconfig`.",
            L"Налаштуйте БД у FullTerminal:\n1. Створіть профіль через `ft_db` (`add_profile`).\n2. Перевірте з'єднання (`test_connection`), перегляньте таблиці (`list_tables`, `describe_table`) або виконайте SQL (`query`).\n3. Відкрийте вкладку БД через `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 4: Deutsch (de)
        {
            {
                L"KI-VERBINDUNGSPROMPT",
                L"Kopiere diesen Prompt in der aktuellen UI-Sprache und füge ihn in Claude, Cursor, Codex oder Antigravity ein, um FullTerminal zu verbinden.",
                L"KI-Verbindungsprompt kopieren",
                L"KI-Verbindungsprompt kopiert!",
                L"KI-Prompt kopieren"
            },
            L"Du bist mit dem FullTerminal-MCP-Server verbunden. Nutze diese Werkzeuge, um Umgebungen zu prüfen und SSH-Server, Befehls-Snippets, Kubernetes-YAML-Manifeste, SSH-Tunnel, Datenbanken und Terminal-Panes direkt in FullTerminal einzurichten.",
            L"MCP-Client-Konfiguration (mcpServers):",
            L"stdio-Transport:",
            L"Streamable-HTTP-Transport:",
            L"Verfügbare MCP-Fähigkeiten:",
            L"- ft_systems: Lokale Shells, WSL2-Distributionen, Docker-Container, Kubernetes-Pods und gespeicherte SSH-Hosts auflisten.",
            L"- ft_vault: SSH-Hosts und Identitäten verwalten, SSH-Schlüssel erzeugen (generate_key), ~/.ssh importieren und known_hosts pflegen.",
            L"- ft_snippet: Wiederverwendbare Kurzbefehle und Kubernetes-YAML-Snippets hinzufügen, aktualisieren, löschen und exportieren.",
            L"- ft_k8s: Kubernetes-YAML-Manifeste & Kubeconfigs importieren, Kontext wechseln, KUBECONFIG an Terminals senden und Inventar exportieren.",
            L"- ft_tunnel: SSH-Port-Forwarding-Tunnel (-L, -R, -D SOCKS5) anlegen, entfernen, starten, stoppen und überwachen.",
            L"- ft_db: SQLite-, PostgreSQL-, MySQL-, SQL-Server- und ODBC-Profile verwalten, Verbindungen testen, Tabellen prüfen und SQL ausführen.",
            L"- ft_workspace: SSH-, SFTP-, Kubernetes-, Datenbank- oder Shell-Tabs in der laufenden GUI öffnen und Ansichten wechseln.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Visuelle Panes auflisten, teilen, steuern, lesen, Swarm-Layouts starten und Sitzungen aufzeichnen.",
            L"- ft_exec / ft_fs: Befehle ausführen sowie Dateien auf Lokal, WSL, Docker, Kubernetes und SSH lesen/schreiben.",
            L"Aktuelle FullTerminal-MCP-Einstellungen:",
            L"Server",
            L"Modus",
            L"Schreibgeschützt",
            L"Lesen / Schreiben",
            L"Benutzerbestätigung",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"EIN",
            L"AUS",
            L"Arbeits- & Sicherheitsregeln:",
            L"1. Registriere neu eingerichtete Server, Kurzbefehle, K8s-YAMLs/Kubeconfigs, Tunnel oder Datenbanken direkt über MCP in FullTerminal.\n"
            L"2. Der Schreibschutz blockiert Änderungen; bei aktiver Bestätigung erscheint vor jedem Schreibvorgang ein Dialog.\n"
            L"3. Gib niemals Passwörter, Passphrasen, private Schlüssel, Kubeconfig-Tokens oder MCP-Bearer-Tokens im Chat aus.",
            L"FullTerminal MCP bietet 16 Werkzeuge für Systemerkennung, SSH-Vault & Keygen, Snippets, Kubernetes-YAMLs/Kubeconfigs, SSH-Tunnel, SQL-Datenbanken, Pane-Orchestrierung und Exec/FS. Speichere eingerichtete Ressourcen direkt in FullTerminal und gib keine Geheimnisse aus.",
            L"Lokalisierter KI-Verbindungsprompt mit FullTerminal-MCP-Konfiguration und Werkzeugübersicht.",
            L"Ablauf zum Einrichten eines neuen Servers in FullTerminal (SSH-Keygen, Vault-Host, Tunnel/Snippet, GUI-Tab).",
            L"Ablauf zum Hinzufügen von Kubernetes-YAML/Kubeconfigs, Kontextwechsel und KUBECONFIG-Export.",
            L"Ablauf zum Anlegen eines Datenbankprofils, Prüfen des Schemas, Ausführen von SQL und Öffnen des DB-Tabs.",
            L"Server in FullTerminal einrichten:\n1. Mit `ft_vault` (`generate_key` + `add_host`) Schlüssel und Verbindungsdaten speichern.\n2. Mit `ft_snippet` (`add`) und `ft_tunnel` (`add`) Shortcuts und Tunnel anlegen.\n3. Mit `ft_workspace` (`open_tab`) einen SSH/SFTP-Tab öffnen. Keine Geheimnisse ausgeben.",
            L"Kubernetes in FullTerminal konfigurieren:\n1. Manifeste/Kubeconfigs via `ft_k8s` (`add_yaml` / `import_file`) hinzufügen.\n2. Kontext via `set_active_kubeconfig` / `set_active_context` wählen.\n3. `KUBECONFIG` via `push_kubeconfig` an offene Terminals senden.",
            L"Datenbank in FullTerminal konfigurieren:\n1. Profil via `ft_db` (`add_profile`) anlegen.\n2. Verbindung testen (`test_connection`), Tabellen prüfen (`list_tables`, `describe_table`) oder SQL ausführen (`query`).\n3. DB-Tab mit `ft_workspace` (`open_tab`, `kind: \"database\"`) öffnen."
        },
        // 5: Français (fr)
        {
            {
                L"PROMPT DE CONNEXION IA",
                L"Copiez ce prompt dans la langue active de l'interface et collez-le dans Claude, Cursor, Codex ou Antigravity pour connecter FullTerminal.",
                L"Copier le prompt de connexion IA",
                L"Prompt de connexion IA copié !",
                L"Copier prompt IA"
            },
            L"Vous êtes connecté au serveur MCP FullTerminal. Utilisez ces outils pour inspecter les environnements et configurer directement dans FullTerminal les serveurs SSH, raccourcis de commandes, manifestes YAML Kubernetes, tunnels SSH, bases de données et panneaux de terminal.",
            L"Configuration du client MCP (mcpServers) :",
            L"Transport stdio :",
            L"Transport Streamable HTTP :",
            L"Capacités MCP disponibles :",
            L"- ft_systems : Lister les shells locaux, distributions WSL2, conteneurs Docker, pods Kubernetes et hôtes SSH enregistrés.",
            L"- ft_vault : Lister, ajouter, modifier et supprimer les hôtes SSH et identités ; générer des clés SSH (generate_key), importer ~/.ssh et gérer known_hosts.",
            L"- ft_snippet : Ajouter, modifier, supprimer et exporter des raccourcis de commandes et extraits YAML Kubernetes.",
            L"- ft_k8s : Importer des YAML et kubeconfigs Kubernetes, changer le contexte actif, pousser KUBECONFIG vers les terminaux et exporter l'inventaire.",
            L"- ft_tunnel : Créer, supprimer, démarrer, arrêter et vérifier les tunnels SSH (-L, -R, -D SOCKS5).",
            L"- ft_db : Gérer les profils SQLite, PostgreSQL, MySQL, SQL Server et ODBC ; tester la connexion, explorer les tables et exécuter du SQL.",
            L"- ft_workspace : Ouvrir des onglets SSH, SFTP, Kubernetes, Base de données ou shell local dans l'interface graphique et naviguer.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record : Piloter les panneaux visuels, lire la sortie, attendre les agents, lancer des grilles swarm et enregistrer les sessions.",
            L"- ft_exec / ft_fs : Exécuter des commandes et lire/écrire des fichiers sur local, WSL, Docker, Kubernetes et SSH.",
            L"Paramètres MCP actuels de FullTerminal :",
            L"Serveur",
            L"Mode",
            L"Lecture seule",
            L"Lecture / Écriture",
            L"Approbation humaine",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"ACTIVÉ",
            L"DÉSACTIVÉ",
            L"Règles de travail et de sécurité :",
            L"1. Lors de la configuration d'un serveur, raccourci, YAML/kubeconfig K8s, tunnel ou base de données, enregistrez-le directement dans FullTerminal via MCP.\n"
            L"2. Le mode lecture seule bloque les écritures ; l'approbation humaine affiche une confirmation avant chaque écriture.\n"
            L"3. N'affichez jamais de mots de passe, phrases secrètes, clés privées, jetons kubeconfig ou jetons Bearer MCP.",
            L"FullTerminal MCP fournit 16 outils pour la découverte système, le coffre SSH & keygen, les snippets, les manifestes/kubeconfigs Kubernetes, les tunnels SSH, les bases SQL, l'orchestration des panneaux et exec/fs. Enregistrez les ressources configurées dans FullTerminal sans divulguer de secrets.",
            L"Prompt de connexion IA localisé avec la configuration client MCP FullTerminal et le guide des outils.",
            L"Guide pour provisionner un nouveau serveur dans FullTerminal (clé SSH, coffre, tunnel/snippet, onglet GUI).",
            L"Guide pour importer des YAML/kubeconfigs Kubernetes, changer de contexte et pousser KUBECONFIG.",
            L"Guide pour configurer un profil de base de données, inspecter le schéma, exécuter du SQL et ouvrir l'onglet BD.",
            L"Provisionner le serveur dans FullTerminal :\n1. Utilisez `ft_vault` (`generate_key` et `add_host`) pour enregistrer l'hôte et sa clé.\n2. Ajoutez des commandes via `ft_snippet` (`add`) et des redirections via `ft_tunnel` (`add`).\n3. Ouvrez un onglet SSH/SFTP via `ft_workspace` (`open_tab`). Ne divulguez aucun secret.",
            L"Configurer Kubernetes dans FullTerminal :\n1. Ajoutez les manifestes ou kubeconfigs avec `ft_k8s` (`add_yaml` / `import_file`).\n2. Changez de cluster/contexte avec `set_active_kubeconfig` / `set_active_context`.\n3. Envoyez `KUBECONFIG` aux terminaux ouverts via `push_kubeconfig`.",
            L"Configurer une base de données dans FullTerminal :\n1. Enregistrez le profil avec `ft_db` (`add_profile`).\n2. Testez la connexion (`test_connection`), listez les tables (`list_tables`, `describe_table`) ou exécutez une requête (`query`).\n3. Ouvrez l'espace SQL avec `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 6: Español (es)
        {
            {
                L"PROMPT DE CONEXIÓN IA",
                L"Copia este prompt en el idioma activo de la interfaz y pégalo en Claude, Cursor, Codex o Antigravity para conectar y configurar FullTerminal.",
                L"Copiar prompt de conexión IA",
                L"¡Prompt de conexión IA copiado!",
                L"Copiar prompt IA"
            },
            L"Estás conectado al servidor MCP de FullTerminal. Usa estas herramientas para inspeccionar entornos y registrar directamente en FullTerminal servidores SSH, comandos rápidos, manifiestos YAML de Kubernetes, túneles SSH, bases de datos y paneles de terminal.",
            L"Configuración del cliente MCP (mcpServers):",
            L"Transporte stdio:",
            L"Transporte Streamable HTTP:",
            L"Capacidades MCP disponibles:",
            L"- ft_systems: Lista shells locales, distros WSL2, contenedores Docker, pods Kubernetes y hosts SSH guardados.",
            L"- ft_vault: Lista, añade, actualiza y elimina hosts SSH e identidades; genera claves SSH (generate_key), importa ~/.ssh y gestiona known_hosts.",
            L"- ft_snippet: Guarda, actualiza, elimina y exporta atajos de comandos y fragmentos YAML de Kubernetes.",
            L"- ft_k8s: Importa manifiestos YAML y kubeconfigs de Kubernetes, cambia el contexto activo, envía KUBECONFIG a terminales y exporta el inventario.",
            L"- ft_tunnel: Crea, elimina, inicia, detiene y consulta túneles SSH (-L local, -R remoto, -D SOCKS5).",
            L"- ft_db: Gestiona perfiles SQLite, PostgreSQL, MySQL, SQL Server y ODBC; prueba conexiones, inspecciona tablas y ejecuta consultas SQL.",
            L"- ft_workspace: Abre pestañas SSH, SFTP, Kubernetes, Base de datos o shell local en la GUI y navega por las vistas.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Lista, divide, envía entrada, lee salida, espera agentes, crea diseños swarm y graba sesiones.",
            L"- ft_exec / ft_fs: Ejecuta comandos y lee/escribe archivos en local, WSL, Docker, Kubernetes y SSH.",
            L"Configuración actual de MCP en FullTerminal:",
            L"Servidor",
            L"Modo",
            L"Solo lectura",
            L"Lectura y escritura",
            L"Aprobación humana",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"ACTIVADO",
            L"DESACTIVADO",
            L"Reglas de flujo y seguridad:",
            L"1. Al configurar un servidor nuevo, atajo, YAML/kubeconfig K8s, túnel o base de datos, regístralo directamente en FullTerminal mediante MCP.\n"
            L"2. El modo solo lectura bloquea escrituras; la aprobación humana pide confirmación antes de modificar nada.\n"
            L"3. Nunca devuelvas contraseñas, frases de paso, claves privadas, tokens kubeconfig ni el token Bearer de MCP.",
            L"FullTerminal MCP ofrece 16 herramientas para descubrir sistemas, bóveda SSH y keygen, snippets, manifiestos/kubeconfigs de Kubernetes, túneles SSH, bases de datos SQL, orquestación visual de paneles y exec/fs. Guarda los recursos en FullTerminal y protege los secretos.",
            L"Prompt de conexión IA localizado con la configuración del cliente MCP de FullTerminal y guía de herramientas.",
            L"Guía para aprovisionar un servidor nuevo en FullTerminal (clave SSH, bóveda, túnel/snippet, pestaña GUI).",
            L"Guía para importar YAML/kubeconfigs de Kubernetes, cambiar de contexto y propagar KUBECONFIG.",
            L"Guía para configurar un perfil de base de datos, inspeccionar tablas, ejecutar SQL y abrir la pestaña BD.",
            L"Aprovisionar servidor en FullTerminal:\n1. Genera una clave con `ft_vault` (`generate_key`) y guarda el host con `add_host`.\n2. Añade atajos con `ft_snippet` (`add`) o túneles con `ft_tunnel` (`add`).\n3. Abre una pestaña SSH/SFTP con `ft_workspace` (`open_tab`). No imprimas secretos.",
            L"Configurar Kubernetes en FullTerminal:\n1. Añade manifiestos o kubeconfigs con `ft_k8s` (`add_yaml` / `import_file`).\n2. Cambia clúster/contexto con `set_active_kubeconfig` / `set_active_context`.\n3. Envía `KUBECONFIG` a las terminales con `push_kubeconfig`.",
            L"Configurar base de datos en FullTerminal:\n1. Registra el perfil con `ft_db` (`add_profile`).\n2. Prueba la conexión (`test_connection`), revisa tablas (`list_tables`, `describe_table`) o consulta (`query`).\n3. Abre la pestaña SQL con `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 7: Italiano (it)
        {
            {
                L"PROMPT DI CONNESSIONE IA",
                L"Copia questo prompt nella lingua attiva dell'interfaccia e incollalo in Claude, Cursor, Codex o Antigravity per collegare FullTerminal.",
                L"Copia prompt di connessione IA",
                L"Prompt di connessione IA copiato!",
                L"Copia prompt IA"
            },
            L"Sei connesso al server MCP di FullTerminal. Usa questi strumenti per ispezionare gli ambienti e configurare direttamente in FullTerminal server SSH, comandi rapidi, manifest YAML Kubernetes, tunnel SSH, database e pannelli terminale.",
            L"Configurazione client MCP (mcpServers):",
            L"Trasporto stdio:",
            L"Trasporto Streamable HTTP:",
            L"Funzionalità MCP disponibili:",
            L"- ft_systems: Elenca shell locali, distribuzioni WSL2, container Docker, pod Kubernetes e host SSH salvati.",
            L"- ft_vault: Elenca, aggiunge, aggiorna e rimuove host SSH e identità; genera chiavi SSH (generate_key), importa ~/.ssh e gestisce known_hosts.",
            L"- ft_snippet: Salva, aggiorna, elimina ed esporta scorciatoie di comandi e snippet YAML Kubernetes.",
            L"- ft_k8s: Importa manifest YAML e kubeconfig Kubernetes, cambia contesto attivo, invia KUBECONFIG ai terminali ed esporta l'inventario.",
            L"- ft_tunnel: Crea, rimuove, avvia, ferma e controlla tunnel SSH (-L locale, -R remoto, -D SOCKS5).",
            L"- ft_db: Gestisce profili SQLite, PostgreSQL, MySQL, SQL Server e ODBC; testa connessioni, ispeziona tabelle ed esegue query SQL.",
            L"- ft_workspace: Apre schede SSH, SFTP, Kubernetes, Database o shell locale nella GUI e naviga tra le viste.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Elenca, divide, invia input, legge schermo, attende agenti, avvia layout swarm e registra sessioni.",
            L"- ft_exec / ft_fs: Esegue comandi e legge/scrive file su locale, WSL, Docker, Kubernetes e SSH.",
            L"Impostazioni MCP attuali di FullTerminal:",
            L"Server",
            L"Modalità",
            L"Sola lettura",
            L"Lettura / Scrittura",
            L"Approvazione umana",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"ATTIVO",
            L"DISATTIVO",
            L"Regole operative e di sicurezza:",
            L"1. Quando configuri un nuovo server, scorciatoia, YAML/kubeconfig K8s, tunnel o database, registralo direttamente in FullTerminal tramite MCP.\n"
            L"2. La modalità sola lettura blocca le scritture; l'approvazione umana mostra una conferma prima di ogni scrittura.\n"
            L"3. Non mostrare mai password, passphrase, chiavi private, token kubeconfig o token Bearer MCP all'utente.",
            L"FullTerminal MCP offre 16 strumenti per scoperta sistemi, SSH Vault e keygen, snippet, manifest/kubeconfig Kubernetes, tunnel SSH, database SQL, orchestrazione pannelli ed exec/fs. Registra le risorse in FullTerminal e non esporre segreti.",
            L"Prompt di connessione IA localizzato con configurazione MCP FullTerminal e guida agli strumenti.",
            L"Guida per configurare un nuovo server in FullTerminal (chiave SSH, vault, tunnel/snippet, scheda GUI).",
            L"Guida per importare YAML/kubeconfig Kubernetes, cambiare contesto e inviare KUBECONFIG ai terminali.",
            L"Guida per configurare un profilo database, ispezionare lo schema, eseguire SQL e aprire l'area DB.",
            L"Configura il server in FullTerminal:\n1. Genera una chiave con `ft_vault` (`generate_key`) e aggiungi l'host con `add_host`.\n2. Salva scorciatoie con `ft_snippet` (`add`) o tunnel con `ft_tunnel` (`add`).\n3. Apri una scheda SSH/SFTP con `ft_workspace` (`open_tab`). Non stampare segreti.",
            L"Configura Kubernetes in FullTerminal:\n1. Aggiungi manifest o kubeconfig con `ft_k8s` (`add_yaml` / `import_file`).\n2. Seleziona cluster/contesto con `set_active_kubeconfig` / `set_active_context`.\n3. Invia `KUBECONFIG` ai terminali con `push_kubeconfig`.",
            L"Configura un database in FullTerminal:\n1. Registra il profilo con `ft_db` (`add_profile`).\n2. Testa la connessione (`test_connection`), ispeziona le tabelle (`list_tables`, `describe_table`) o esegui SQL (`query`).\n3. Apri la scheda DB con `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 8: Português (pt)
        {
            {
                L"PROMPT DE CONEXÃO IA",
                L"Copie este prompt no idioma ativo da interface e cole no Claude, Cursor, Codex ou Antigravity para conectar e configurar o FullTerminal.",
                L"Copiar prompt de conexão IA",
                L"Prompt de conexão IA copiado!",
                L"Copiar prompt IA"
            },
            L"Você está conectado ao servidor MCP do FullTerminal. Use estas ferramentas para inspecionar ambientes e registrar diretamente no FullTerminal servidores SSH, atalhos de comando, manifestos YAML Kubernetes, túneis SSH, bancos de dados e painéis de terminal.",
            L"Configuração do cliente MCP (mcpServers):",
            L"Transporte stdio:",
            L"Transporte Streamable HTTP:",
            L"Recursos MCP disponíveis:",
            L"- ft_systems: Lista shells locais, distros WSL2, contêineres Docker, pods Kubernetes e hosts SSH salvos.",
            L"- ft_vault: Lista, adiciona, atualiza e remove hosts SSH e identidades; gera chaves SSH (generate_key), importa ~/.ssh e gerencia known_hosts.",
            L"- ft_snippet: Salva, atualiza, exclui e exporta atalhos de comandos e snippets YAML do Kubernetes.",
            L"- ft_k8s: Importa YAML e kubeconfigs Kubernetes, alterna o contexto ativo, envia KUBECONFIG para terminais e exporta o inventário.",
            L"- ft_tunnel: Cria, remove, inicia, para e monitora túneis SSH (-L local, -R remoto, -D SOCKS5).",
            L"- ft_db: Gerencia perfis SQLite, PostgreSQL, MySQL, SQL Server e ODBC; testa conexões, lista tabelas e executa consultas SQL.",
            L"- ft_workspace: Abre abas SSH, SFTP, Kubernetes, Banco de dados ou shell local na GUI e navega entre telas.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Lista, divide, envia comandos, lê saída, aguarda agentes, cria layouts swarm e grava sessões.",
            L"- ft_exec / ft_fs: Executa comandos e lê/grava arquivos em alvos locais, WSL, Docker, Kubernetes e SSH.",
            L"Configurações atuais do MCP FullTerminal:",
            L"Servidor",
            L"Modo",
            L"Somente leitura",
            L"Leitura / Gravação",
            L"Aprovação humana",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"ATIVO",
            L"DESATIVADO",
            L"Regras de fluxo e segurança:",
            L"1. Ao configurar um novo servidor, atalho, YAML/kubeconfig K8s, túnel ou banco de dados, registre-o diretamente no FullTerminal via MCP.\n"
            L"2. O modo somente leitura bloqueia gravações; a aprovação humana exibe confirmação antes de gravar.\n"
            L"3. Nunca exiba senhas, passphrases, chaves privadas, tokens kubeconfig ou tokens Bearer MCP ao usuário.",
            L"O FullTerminal MCP oferece 16 ferramentas para descoberta de sistemas, cofre SSH e keygen, snippets, manifestos/kubeconfigs Kubernetes, túneis SSH, bancos SQL, orquestração de painéis e exec/fs. Registre os recursos no FullTerminal e nunca vaze segredos.",
            L"Prompt de conexão IA localizado com configuração de cliente MCP do FullTerminal e guia de ferramentas.",
            L"Guia para provisionar um novo servidor no FullTerminal (chave SSH, cofre, túnel/snippet, aba GUI).",
            L"Guia para importar YAML/kubeconfigs Kubernetes, trocar contexto e enviar KUBECONFIG aos terminais.",
            L"Guia para configurar um perfil de banco de dados, inspecionar esquema, executar SQL e abrir a aba DB.",
            L"Provisionar servidor no FullTerminal:\n1. Gere uma chave com `ft_vault` (`generate_key`) e cadastre o host com `add_host`.\n2. Adicione atalhos com `ft_snippet` (`add`) ou túneis com `ft_tunnel` (`add`).\n3. Abra uma aba SSH/SFTP com `ft_workspace` (`open_tab`). Nunca exiba segredos.",
            L"Configurar Kubernetes no FullTerminal:\n1. Adicione manifestos ou kubeconfigs com `ft_k8s` (`add_yaml` / `import_file`).\n2. Troque cluster/contexto com `set_active_kubeconfig` / `set_active_context`.\n3. Envie `KUBECONFIG` para terminais com `push_kubeconfig`.",
            L"Configurar banco de dados no FullTerminal:\n1. Cadastre o perfil com `ft_db` (`add_profile`).\n2. Teste a conexão (`test_connection`), inspecione tabelas (`list_tables`, `describe_table`) ou execute SQL (`query`).\n3. Abra a aba SQL com `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 9: Nederlands (nl)
        {
            {
                L"AI-VERBINDINGSPROMPT",
                L"Kopieer deze prompt in de actieve UI-taal en plak hem in Claude, Cursor, Codex of Antigravity om FullTerminal te verbinden.",
                L"Kopieer AI-verbindingsprompt",
                L"AI-verbindingsprompt gekopieerd!",
                L"Kopieer AI-prompt"
            },
            L"Je bent verbonden met de FullTerminal MCP-server. Gebruik deze tools om omgevingen te inspecteren en SSH-servers, snelkoppelingscommando's, Kubernetes YAML-manifesten, SSH-tunnels, databases en terminalvensters rechtstreeks in FullTerminal in te stellen.",
            L"MCP-clientconfiguratie (mcpServers):",
            L"stdio-transport:",
            L"Streamable HTTP-transport:",
            L"Beschikbare MCP-mogelijkheden:",
            L"- ft_systems: Toon lokale shells, WSL2-distro's, Docker-containers, Kubernetes-pods en opgeslagen SSH-hosts.",
            L"- ft_vault: Beheer SSH-hosts en identiteiten; genereer SSH-sleutels (generate_key), importeer ~/.ssh en beheer known_hosts.",
            L"- ft_snippet: Bewaar, wijzig, verwijder en exporteer herbruikbare commando-snippets en Kubernetes YAML-fragmenten.",
            L"- ft_k8s: Importeer Kubernetes YAML-manifesten en kubeconfigs, wissel van context, stuur KUBECONFIG naar terminals en exporteer inventaris.",
            L"- ft_tunnel: Maak, verwijder, start, stop en controleer SSH port-forwarding tunnels (-L, -R, -D SOCKS5).",
            L"- ft_db: Beheer SQLite-, PostgreSQL-, MySQL-, SQL Server- en ODBC-profielen; test verbindingen, bekijk tabellen en voer SQL uit.",
            L"- ft_workspace: Open SSH-, SFTP-, Kubernetes-, Database- of shell-tabbladen in de actieve GUI en wissel weergaven.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Beheer en lees terminalpanelen, wacht op agents, start swarm-rasters en neem sessies op.",
            L"- ft_exec / ft_fs: Voer commando's uit en lees/schrijf bestanden op lokaal, WSL, Docker, Kubernetes en SSH.",
            L"Huidige FullTerminal MCP-instellingen:",
            L"Server",
            L"Modus",
            L"Alleen-lezen",
            L"Lezen / Schrijven",
            L"Menselijke goedkeuring",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"AAN",
            L"UIT",
            L"Werkwijze & beveiligingsregels:",
            L"1. Registreer nieuwe servers, snelkoppelingen, K8s YAML/kubeconfigs, tunnels of databases rechtstreeks in FullTerminal via MCP.\n"
            L"2. Alleen-lezen blokkeert wijzigingen; bij menselijke goedkeuring verschijnt vóór elke schrijfactie een bevestiging.\n"
            L"3. Toon nooit wachtwoorden, passphrases, privésleutels, kubeconfig-tokens of MCP Bearer-tokens aan de gebruiker.",
            L"FullTerminal MCP biedt 16 tools voor systeemdetectie, SSH Vault & keygen, snippets, Kubernetes YAML/kubeconfigs, SSH-tunnels, SQL-databases, pane-orkestratie en exec/fs. Sla geconfigureerde bronnen op in FullTerminal zonder geheimen te lekken.",
            L"Gelokaliseerde AI-verbindingsprompt met FullTerminal MCP-configuratie en toolgids.",
            L"Werkwijze voor het inrichten van een nieuwe server in FullTerminal (SSH-sleutel, vault-host, tunnel/snippet, GUI-tab).",
            L"Werkwijze voor het importeren van Kubernetes YAML/kubeconfigs, contextwissel en KUBECONFIG-push.",
            L"Werkwijze voor het instellen van een databaseprofiel, schema-inspectie, SQL en openen van de DB-werkruimte.",
            L"Server inrichten in FullTerminal:\n1. Gebruik `ft_vault` (`generate_key` en `add_host`) om de host en sleutel op te slaan.\n2. Voeg snelkoppelingen toe via `ft_snippet` (`add`) of tunnels via `ft_tunnel` (`add`).\n3. Open een SSH/SFTP-tab met `ft_workspace` (`open_tab`). Toon nooit geheimen.",
            L"Kubernetes configureren in FullTerminal:\n1. Voeg manifesten of kubeconfigs toe via `ft_k8s` (`add_yaml` / `import_file`).\n2. Kies cluster/context met `set_active_kubeconfig` / `set_active_context`.\n3. Stuur `KUBECONFIG` naar terminals met `push_kubeconfig`.",
            L"Database configureren in FullTerminal:\n1. Sla het profiel op via `ft_db` (`add_profile`).\n2. Test verbinding (`test_connection`), bekijk tabellen (`list_tables`, `describe_table`) of voer SQL uit (`query`).\n3. Open de DB-tab via `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 10: Polski (pl)
        {
            {
                L"PROMPT POŁĄCZENIA AI",
                L"Skopiuj ten prompt w aktywnym języku interfejsu i wklej go do Claude, Cursor, Codex lub Antigravity, aby połączyć FullTerminal.",
                L"Kopiuj prompt połączenia AI",
                L"Prompt połączenia AI skopiowany!",
                L"Kopiuj prompt AI"
            },
            L"Połączono z serwerem MCP FullTerminal. Użyj tych narzędzi do analizy środowisk oraz bezpośredniej konfiguracji serwerów SSH, skrótów poleceń, manifestów YAML Kubernetes, tuneli SSH, baz danych i paneli terminala w FullTerminal.",
            L"Konfiguracja klienta MCP (mcpServers):",
            L"Transport stdio:",
            L"Transport Streamable HTTP:",
            L"Dostępne możliwości MCP:",
            L"- ft_systems: Wyświetla lokalne powłoki, dystrybucje WSL2, kontenery Docker, pody Kubernetes i zapisane hosty SSH.",
            L"- ft_vault: Zarządza hostami SSH i tożsamościami; generuje klucze SSH (generate_key), importuje ~/.ssh i obsługuje known_hosts.",
            L"- ft_snippet: Dodaje, aktualizuje, usuwa i eksportuje skróty poleceń oraz snippety YAML Kubernetes.",
            L"- ft_k8s: Importuje manifesty YAML i pliki kubeconfig Kubernetes, przełącza kontekst, wysyła KUBECONFIG do terminali i eksportuje infrastrukturę.",
            L"- ft_tunnel: Tworzy, usuwa, uruchamia, zatrzymuje i sprawdza tunele SSH (-L, -R, -D SOCKS5).",
            L"- ft_db: Zarządza profilami SQLite, PostgreSQL, MySQL, SQL Server i ODBC; testuje połączenia, przegląda tabele i wykonuje SQL.",
            L"- ft_workspace: Otwiera karty SSH, SFTP, Kubernetes, Bazy danych lub powłoki w uruchomionym GUI oraz zmienia widoki.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: Zarządza panelami terminala, odczytuje wyjście, czeka na agentów, tworzy układy swarm i nagrywa sesje.",
            L"- ft_exec / ft_fs: Wykonuje polecenia oraz odczytuje/zapisuje pliki w systemach lokalnych, WSL, Docker, Kubernetes i SSH.",
            L"Aktualne ustawienia MCP FullTerminal:",
            L"Serwer",
            L"Tryb",
            L"Tylko do odczytu",
            L"Odczyt i zapis",
            L"Zgoda użytkownika",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"WŁ.",
            L"WYŁ.",
            L"Zasady pracy i bezpieczeństwa:",
            L"1. Podczas konfiguracji nowego serwera, skrótu, pliku K8s YAML/kubeconfig, tunelu lub bazy danych zapisuj je bezpośrednio w FullTerminal przez MCP.\n"
            L"2. Tryb tylko do odczytu blokuje zapis; włączona zgoda użytkownika wyświetla okno potwierdzenia przed zapisem.\n"
            L"3. Nigdy nie wypisuj użytkownikowi haseł, fraz dostępu, kluczy prywatnych, tokenów kubeconfig ani tokena Bearer MCP.",
            L"FullTerminal MCP udostępnia 16 narzędzi: odkrywanie systemów, SSH Vault i keygen, snippety, YAML/kubeconfig Kubernetes, tunele SSH, bazy SQL, orkiestrację paneli oraz exec/fs. Zapisuj zasoby w FullTerminal i nigdy nie ujawniaj sekretów.",
            L"Zlokalizowany prompt połączenia AI z konfiguracją klienta MCP FullTerminal i przewodnikiem po narzędziach.",
            L"Przewodnik konfiguracji nowego serwera w FullTerminal (klucz SSH, host w skarbcu, tunel/snippet, karta GUI).",
            L"Przewodnik importu YAML/kubeconfig Kubernetes, zmiany kontekstu i wysłania KUBECONFIG do terminali.",
            L"Przewodnik konfiguracji profilu bazy danych, podglądu schematu, zapytań SQL i otwarcia karty BD.",
            L"Skonfiguruj serwer w FullTerminal:\n1. Wygeneruj klucz przez `ft_vault` (`generate_key`) i zapisz hosta przez `add_host`.\n2. Dodaj skróty przez `ft_snippet` (`add`) oraz przekierowania przez `ft_tunnel` (`add`).\n3. Otwórz kartę SSH/SFTP przez `ft_workspace` (`open_tab`). Nie wypisuj sekretów.",
            L"Skonfiguruj Kubernetes w FullTerminal:\n1. Dodaj manifesty lub kubeconfig przez `ft_k8s` (`add_yaml` / `import_file`).\n2. Przełącz klaster/kontekst przez `set_active_kubeconfig` / `set_active_context`.\n3. Wyślij `KUBECONFIG` do terminali przez `push_kubeconfig`.",
            L"Skonfiguruj bazę danych w FullTerminal:\n1. Zapisz profil przez `ft_db` (`add_profile`).\n2. Przetestuj połączenie (`test_connection`), sprawdź tabele (`list_tables`, `describe_table`) lub wykonaj SQL (`query`).\n3. Otwórz kartę SQL przez `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 11: 简体中文 (zh)
        {
            {
                L"AI 连接提示词",
                L"复制当前界面语言的提示词并粘贴到 Claude、Cursor、Codex 或 Antigravity，即可连接并配置 FullTerminal。",
                L"复制 AI 连接提示词",
                L"AI 连接提示词已复制！",
                L"复制 AI 提示词"
            },
            L"你已连接到 FullTerminal MCP 服务器。请使用这些工具检查环境，并直接在 FullTerminal 中配置和管理 SSH 服务器、快捷命令、Kubernetes YAML 清单、SSH 隧道、数据库及终端分屏。",
            L"MCP 客户端配置 (mcpServers):",
            L"stdio 传输:",
            L"Streamable HTTP 传输:",
            L"可用的 MCP 能力:",
            L"- ft_systems: 列出本地 Shell、WSL2 发行版、Docker 容器、Kubernetes Pod/工作负载及已保存的 SSH 主机。",
            L"- ft_vault: 列出、添加、更新和删除 SSH 主机与密钥凭据；生成 SSH 密钥 (generate_key)、导入 ~/.ssh 并管理 known_hosts。",
            L"- ft_snippet: 保存、更新、删除和导出可复用快捷命令与 Kubernetes YAML 片段。",
            L"- ft_k8s: 导入/添加 Kubernetes YAML 清单和 kubeconfig，切换集群上下文，向终端推送 KUBECONFIG 或导出基础设施 YAML。",
            L"- ft_tunnel: 创建、删除、启动、停止和查看 SSH 端口转发隧道（本地 -L、远程 -R、动态 SOCKS5 -D）。",
            L"- ft_db: 管理 SQLite、PostgreSQL、MySQL/MariaDB、SQL Server 和 ODBC 连接；测试连接、查看表结构并执行 SQL 查询。",
            L"- ft_workspace: 在运行中的 GUI 内打开 SSH、SFTP、Kubernetes、数据库或本地终端标签页并切换视图。",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: 列出、分屏、发送命令、读取输出、等待 AI 代理、创建 Swarm 网格并录制会话。",
            L"- ft_exec / ft_fs: 在本地、WSL、Docker、Kubernetes 和 SSH 目标上执行命令及读写文件。",
            L"当前 FullTerminal MCP 设置:",
            L"服务器",
            L"模式",
            L"只读",
            L"读写",
            L"人工审批",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"开启",
            L"关闭",
            L"工作流与安全规则:",
            L"1. 配置新服务器、快捷命令、K8s YAML/kubeconfig、隧道或数据库时，请直接通过 MCP 工具写入 FullTerminal。\n"
            L"2. 只读模式会拦截写入操作；开启人工审批时，每次写入都会弹窗确认。\n"
            L"3. 切勿向用户回显密码、私钥、密钥口令、kubeconfig 令牌或 MCP Bearer 令牌。",
            L"FullTerminal MCP 提供 16 个工具，涵盖系统发现、SSH 凭据与密钥生成、命令/YAML 片段、Kubernetes 清单与 kubeconfig、SSH 隧道、原生 SQL 数据库、可视分屏编排及远程执行/文件操作。请将新建配置直接保存至 FullTerminal，严禁泄露机密。",
            L"包含 FullTerminal MCP 客户端配置与工具指南的本地化 AI 连接提示词。",
            L"在 FullTerminal 中配置新服务器的工作流（生成 SSH 密钥、添加主机、创建隧道/片段、打开标签页）。",
            L"导入 Kubernetes YAML/kubeconfig、切换上下文并向终端推送 KUBECONFIG 的工作流。",
            L"配置数据库档案、查看表结构、执行 SQL 并打开数据库工作区的工作流。",
            L"在 FullTerminal 中配置服务器:\n1. 使用 `ft_vault`（`generate_key` 与 `add_host`）生成密钥并保存连接信息。\n2. 使用 `ft_snippet`（`add`）保存常用命令，或用 `ft_tunnel`（`add`）添加端口转发。\n3. 使用 `ft_workspace`（`open_tab`）打开 SSH/SFTP 标签页。严禁输出密码或私钥。",
            L"在 FullTerminal 中配置 Kubernetes:\n1. 使用 `ft_k8s`（`add_yaml` 或 `import_file`）添加 YAML 清单或 kubeconfig。\n2. 使用 `set_active_kubeconfig` / `set_active_context` 切换上下文。\n3. 使用 `push_kubeconfig` 向打开的终端推送 `KUBECONFIG`。",
            L"在 FullTerminal 中配置数据库:\n1. 使用 `ft_db`（`add_profile`）注册连接配置。\n2. 测试连接（`test_connection`），查看表结构（`list_tables`、`describe_table`）或执行 SQL（`query`）。\n3. 使用 `ft_workspace`（`open_tab`, `kind: \"database\"`）打开数据库标签页。"
        },
        // 12: 日本語 (ja)
        {
            {
                L"AI 接続プロンプト",
                L"現在の表示言語でこのプロンプトをコピーし、Claude・Cursor・Codex・Antigravity に貼り付けて FullTerminal に接続できます。",
                L"AI 接続プロンプトをコピー",
                L"AI 接続プロンプトをコピーしました！",
                L"AI プロンプトコピー"
            },
            L"FullTerminal MCP サーバーに接続されています。これらのツールを使って環境を確認し、SSH サーバー、ショートカットコマンド、Kubernetes YAML マニフェスト、SSH トンネル、データベース、ターミナルペインを FullTerminal 内に直接設定できます。",
            L"MCP クライアント設定 (mcpServers):",
            L"stdio トランスポート:",
            L"Streamable HTTP トランスポート:",
            L"利用可能な MCP 機能:",
            L"- ft_systems: ローカルシェル、WSL2、Docker コンテナ、Kubernetes Pod/ワークロード、保存済み SSH ホストを一覧表示。",
            L"- ft_vault: SSH ホストと認証情報の一覧・追加・更新・削除、SSH 鍵生成 (generate_key)、~/.ssh インポート、known_hosts 管理。",
            L"- ft_snippet: 再利用可能なコマンドショートカットや Kubernetes YAML スニペットの保存・更新・削除・エクスポート。",
            L"- ft_k8s: Kubernetes YAML と kubeconfig の追加/インポート、コンテキスト切替、端末への KUBECONFIG 反映、構成エクスポート。",
            L"- ft_tunnel: SSH ポートフォワーディング (-L / -R / -D SOCKS5) の作成・削除・開始・停止・状態確認。",
            L"- ft_db: SQLite・PostgreSQL・MySQL・SQL Server・ODBC プロファイル管理、接続テスト、テーブル確認、SQL 実行。",
            L"- ft_workspace: 実行中の GUI で SSH・SFTP・Kubernetes・DB・シェルタブを開き、画面を切り替え。",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: ペイン操作、出力読取、エージェント待機、Swarm レイアウト起動、セッション録画。",
            L"- ft_exec / ft_fs: ローカル・WSL・Docker・Kubernetes・SSH でのコマンド実行およびファイル読み書き。",
            L"現在の FullTerminal MCP 設定:",
            L"サーバー",
            L"モード",
            L"読み取り専用",
            L"読み書き可能",
            L"ユーザー承認",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"有効",
            L"無効",
            L"運用・セキュリティルール:",
            L"1. 新規サーバー、ショートカット、K8s YAML/kubeconfig、トンネル、DB を構築したら MCP ツールで直接 FullTerminal に登録してください。\n"
            L"2. 読み取り専用モードでは書き込みが拒否され、承認が有効な場合は書き込み前に確認ダイアログが表示されます。\n"
            L"3. パスワード、パスフレーズ、秘密鍵、kubeconfig トークン、MCP Bearer トークンを絶対に出力しないでください。",
            L"FullTerminal MCP はシステム検出、SSH Vault/鍵生成、スニペット、Kubernetes YAML/kubeconfig、SSH トンネル、SQL DB、ペイン制御、リモート実行/FS の 16 ツールを提供します。構成したリソースを直接保存し、機密情報を出力しないでください。",
            L"FullTerminal MCP クライアント設定とツールガイドを含むローカライズ済み AI 接続プロンプト。",
            L"FullTerminal で新規サーバーをセットアップする手順（SSH 鍵生成、Vault 登録、トンネル/スニペット、GUI タブ）。",
            L"Kubernetes YAML/kubeconfig 追加、コンテキスト切替、端末への KUBECONFIG 配信手順。",
            L"データベースプロファイル登録、スキーマ確認、SQL 実行、DB ワークスペース起動手順。",
            L"FullTerminal にサーバーを登録する:\n1. `ft_vault`（`generate_key` と `add_host`）で鍵と接続先を保存。\n2. `ft_snippet`（`add`）で管理コマンド、`ft_tunnel`（`add`）でポート転送を追加。\n3. `ft_workspace`（`open_tab`）で SSH/SFTP タブを開く。機密情報は表示しないこと。",
            L"FullTerminal で Kubernetes を設定する:\n1. `ft_k8s`（`add_yaml` / `import_file`）で YAML や kubeconfig を追加。\n2. `set_active_kubeconfig` / `set_active_context` でコンテキストを切り替え。\n3. `push_kubeconfig` で開いている端末に `KUBECONFIG` を反映。",
            L"FullTerminal でデータベースを設定する:\n1. `ft_db`（`add_profile`）で接続情報を登録。\n2. 接続確認（`test_connection`）、スキーマ確認（`list_tables` / `describe_table`）、SQL 実行（`query`）。\n3. `ft_workspace`（`open_tab`, `kind: \"database\"`）で DB タブを開く。"
        },
        // 13: 한국어 (ko)
        {
            {
                L"AI 연결 프롬프트",
                L"현재 인터페이스 언어로 된 이 프롬프트를 복사하여 Claude, Cursor, Codex 또는 Antigravity에 붙여넣으면 FullTerminal에 연결할 수 있습니다.",
                L"AI 연결 프롬프트 복사",
                L"AI 연결 프롬프트가 복사되었습니다!",
                L"AI 프롬프트 복사"
            },
            L"FullTerminal MCP 서버에 연결되었습니다. 이 도구를 사용하여 환경을 조회하고 SSH 서버, 단축 명령, Kubernetes YAML 매니페스트, SSH 터널, 데이터베이스 및 터미널 창을 FullTerminal에 직접 구성할 수 있습니다.",
            L"MCP 클라이언트 구성 (mcpServers):",
            L"stdio 전송:",
            L"Streamable HTTP 전송:",
            L"사용 가능한 MCP 기능:",
            L"- ft_systems: 로컬 셸, WSL2 배포판, Docker 컨테이너, Kubernetes 파드 및 저장된 SSH 호스트 목록 조회.",
            L"- ft_vault: SSH 호스트와 자격 증명 조회/추가/수정/삭제, SSH 키 생성(generate_key), ~/.ssh 가져오기 및 known_hosts 관리.",
            L"- ft_snippet: 재사용 가능한 명령 단축키와 Kubernetes YAML 스니펫 저장, 수정, 삭제 및 내보내기.",
            L"- ft_k8s: Kubernetes YAML/kubeconfig 추가 및 가져오기, 활성 컨텍스트 전환, 터미널로 KUBECONFIG 전송, 인벤토리 내보내기.",
            L"- ft_tunnel: SSH 포트 포워딩 터널(-L, -R, -D SOCKS5) 생성, 삭제, 시작, 중지 및 상태 조회.",
            L"- ft_db: SQLite, PostgreSQL, MySQL, SQL Server, ODBC 프로필 관리; 연결 테스트, 테이블 조회 및 SQL 쿼리 실행.",
            L"- ft_workspace: 실행 중인 GUI에서 SSH, SFTP, Kubernetes, DB 또는 로컬 셸 탭 열기 및 화면 이동.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: 터미널 창 분할/입력/출력 읽기, 에이전트 대기, 스웜 그리드 생성 및 세션 녹화.",
            L"- ft_exec / ft_fs: 로컬, WSL, Docker, Kubernetes 및 SSH 대상에서 명령 실행 및 파일 읽기/쓰기.",
            L"현재 FullTerminal MCP 설정:",
            L"서버",
            L"모드",
            L"읽기 전용",
            L"읽기 / 쓰기",
            L"사용자 승인",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"켜짐",
            L"꺼짐",
            L"작업 및 보안 규칙:",
            L"1. 새 서버, 단축 명령, K8s YAML/kubeconfig, 터널 또는 DB를 설정할 때 MCP 도구를 통해 FullTerminal에 직접 등록하세요.\n"
            L"2. 읽기 전용 모드에서는 쓰기가 차단되며, 사용자 승인이 켜져 있으면 쓰기 전 확인 창이 표시됩니다.\n"
            L"3. 비밀번호, 암호 문구, 개인 키, kubeconfig 토큰 또는 MCP Bearer 토큰을 절대 출력하지 마세요.",
            L"FullTerminal MCP는 시스템 탐색, SSH Vault/키 생성, 스니펫, Kubernetes YAML/kubeconfig, SSH 터널, SQL DB, 창 오케스트레이션 및 exec/fs를 위한 16개 도구를 제공합니다. 리소스를 FullTerminal에 직접 저장하고 비밀 정보를 노출하지 마세요.",
            L"FullTerminal MCP 클라이언트 구성 및 도구 가이드가 포함된 현지화된 AI 연결 프롬프트.",
            L"FullTerminal에서 새 서버를 구성하는 워크플로(SSH 키 생성, 호스트 등록, 터널/스니펫, GUI 탭 열기).",
            L"Kubernetes YAML/kubeconfig 추가, 컨텍스트 전환 및 터미널 KUBECONFIG 적용 워크플로.",
            L"데이터베이스 프로필 등록, 스키마 확인, SQL 실행 및 DB 탭 열기 워크플로.",
            L"FullTerminal에 서버 구성하기:\n1. `ft_vault`(`generate_key` 및 `add_host`)로 키와 호스트 정보를 저장하세요.\n2. `ft_snippet`(`add`)과 `ft_tunnel`(`add`)로 단축 명령과 포트 포워딩을 추가하세요.\n3. `ft_workspace`(`open_tab`)로 SSH/SFTP 탭을 여세요. 비밀 값은 출력하지 마세요.",
            L"FullTerminal에서 Kubernetes 구성하기:\n1. `ft_k8s`(`add_yaml` / `import_file`)로 YAML 또는 kubeconfig를 추가하세요.\n2. `set_active_kubeconfig` / `set_active_context`로 클러스터/컨텍스트를 전환하세요.\n3. `push_kubeconfig`로 열린 터미널에 `KUBECONFIG`를 전달하세요.",
            L"FullTerminal에서 데이터베이스 구성하기:\n1. `ft_db`(`add_profile`)로 연결 프로필을 등록하세요.\n2. 연결 테스트(`test_connection`), 테이블 조회(`list_tables`, `describe_table`) 또는 SQL 실행(`query`)을 수행하세요.\n3. `ft_workspace`(`open_tab`, `kind: \"database\"`)로 DB 탭을 여세요."
        },
        // 14: العربية (ar)
        {
            {
                L"موجه اتصال الذكاء الاصطناعي",
                L"انسخ هذا الموجه بلغة الواجهة الحالية والصقه في Claude أو Cursor أو Codex أو Antigravity للاتصال بـ FullTerminal وإعداده.",
                L"نسخ موجه اتصال الذكاء الاصطناعي",
                L"تم نسخ موجه اتصال الذكاء الاصطناعي!",
                L"نسخ موجه AI"
            },
            L"أنت متصل بخادم MCP الخاص بـ FullTerminal. استخدم هذه الأدوات لاستكشاف البيئات وتكوين خوادم SSH واختصارات الأوامر وملفات Kubernetes YAML وأنفاق SSH وقواعد البيانات ونوافذ الطرفية مباشرة داخل FullTerminal.",
            L"إعدادات عميل MCP (mcpServers):",
            L"نقل stdio:",
            L"نقل Streamable HTTP:",
            L"قدرات MCP المتوفرة:",
            L"- ft_systems: عرض الأصداف المحلية وتوزيعات WSL2 وحاويات Docker ووحدات Kubernetes وخوادم SSH المحفوظة.",
            L"- ft_vault: إدارة خوادم SSH والهويات؛ إنشاء مفاتيح SSH (generate_key)، واستيراد ~/.ssh وإدارة known_hosts.",
            L"- ft_snippet: حفظ وتحديث وحذف وتصدير اختصارات الأوامر ومقاطع Kubernetes YAML.",
            L"- ft_k8s: إضافة واستيراد ملفات YAML و kubeconfig، وتبديل السياق النشط، ودفع KUBECONFIG إلى الطرفيات وتصدير البنية.",
            L"- ft_tunnel: إنشاء وحذف وتشغيل وإيقاف وفحص أنفاق SSH (-L، -R، -D SOCKS5).",
            L"- ft_db: إدارة ملفات SQLite و PostgreSQL و MySQL و SQL Server و ODBC؛ اختبار الاتصال، عرض الجداول وتنفيذ SQL.",
            L"- ft_workspace: فتح علامات تبويب SSH أو SFTP أو Kubernetes أو قواعد البيانات أو الطرفية في الواجهة الرسومية.",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: إدارة الأجزاء المرئية، قراءة المخرجات، انتظار الوكلاء، تشغيل شبكات Swarm وتسجيل الجلسات.",
            L"- ft_exec / ft_fs: تنفيذ الأوامر وقراءة/كتابة الملفات عبر المحلي و WSL و Docker و Kubernetes و SSH.",
            L"إعدادات MCP الحالية في FullTerminal:",
            L"الخادم",
            L"الوضع",
            L"للقراءة فقط",
            L"قراءة وكتابة",
            L"موافقة المستخدم",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"مفعل",
            L"معطل",
            L"قواعد العمل والأمان:",
            L"1. عند إعداد خادم جديد أو اختصار أو K8s YAML/kubeconfig أو نفق أو قاعدة بيانات، سجلها مباشرة في FullTerminal عبر MCP.\n"
            L"2. وضع القراءة فقط يمنع التعديلات؛ وتطلب موافقة المستخدم تأكيدًا قبل أي عملية كتابة.\n"
            L"3. لا تعرض أبدًا كلمات المرور أو المفاتيح الخاصة أو رموز kubeconfig أو رمز Bearer الخاص بـ MCP.",
            L"يوفر FullTerminal MCP 16 أداة لاكتشاف الأنظمة، وخزينة SSH وإنشاء المفاتيح، والاختصارات، وملفات Kubernetes YAML/kubeconfig، وأنفاق SSH، وقواعد بيانات SQL، وإدارة النوافذ، والتنفيذ والملفات. سجل الموارد في FullTerminal ولا تكشف الأسرار.",
            L"موجه اتصال AI مترجم يتضمن إعدادات عميل FullTerminal MCP ودليل الأدوات.",
            L"دليل إعداد خادم جديد في FullTerminal (مفتاح SSH، الخزينة، النفق/الاختصار، تبويب الواجهة).",
            L"دليل استيراد Kubernetes YAML/kubeconfig وتبديل السياق وإرسال KUBECONFIG للطرفيات.",
            L"دليل إعداد قاعدة بيانات وفحص الجداول وتنفيذ SQL وفتح مساحة عمل قاعدة البيانات.",
            L"إعداد الخادم في FullTerminal:\n1. استخدم `ft_vault` (`generate_key` و `add_host`) لإنشاء المفتاح وحفظ الخادم.\n2. أضف اختصارات بـ `ft_snippet` (`add`) وأنفاق بـ `ft_tunnel` (`add`).\n3. افتح تبويب SSH/SFTP بـ `ft_workspace` (`open_tab`). لا تطبع الأسرار.",
            L"إعداد Kubernetes في FullTerminal:\n1. أضف الملفات عبر `ft_k8s` (`add_yaml` / `import_file`).\n2. بدّل السياق عبر `set_active_kubeconfig` / `set_active_context`.\n3. ادفع `KUBECONFIG` للطرفيات عبر `push_kubeconfig`.",
            L"إعداد قاعدة بيانات في FullTerminal:\n1. أضف الملف الشخصي عبر `ft_db` (`add_profile`).\n2. اختبر الاتصال (`test_connection`)، افحص الجداول (`list_tables`, `describe_table`) أو نفذ استعلامًا (`query`).\n3. افتح تبويب قاعدة البيانات عبر `ft_workspace` (`open_tab`, `kind: \"database\"`)."
        },
        // 15: हिन्दी (hi)
        {
            {
                L"AI कनेक्शन प्रॉम्प्ट",
                L"वर्तमान इंटरफ़ेस भाषा में यह प्रॉम्प्ट कॉपी करें और FullTerminal को जोड़ने के लिए Claude, Cursor, Codex या Antigravity में पेस्ट करें।",
                L"AI कनेक्शन प्रॉम्प्ट कॉपी करें",
                L"AI कनेक्शन प्रॉम्प्ट कॉपी हो गया!",
                L"AI प्रॉम्प्ट कॉपी करें"
            },
            L"आप FullTerminal MCP सर्वर से जुड़े हैं। इन टूल्स का उपयोग करके वातावरण की जाँच करें और सीधे FullTerminal में SSH सर्वर, शॉर्टकट कमांड, Kubernetes YAML मैनिफ़ेस्ट, SSH टनल, डेटाबेस और टर्मिनल पेन कॉन्फ़िगर करें।",
            L"MCP क्लाइंट कॉन्फ़िगरेशन (mcpServers):",
            L"stdio ट्रांसपोर्ट:",
            L"Streamable HTTP ट्रांसपोर्ट:",
            L"उपलब्ध MCP क्षमताएँ:",
            L"- ft_systems: लोकल शेल, WSL2 डिस्ट्रो, Docker कंटेनर, Kubernetes पॉड और सहेजे गए SSH होस्ट सूचीबद्ध करें।",
            L"- ft_vault: SSH होस्ट और पहचान जोड़ें, अपडेट करें, हटाएँ; SSH कुंजी बनाएँ (generate_key), ~/.ssh इम्पोर्ट करें और known_hosts प्रबंधित करें।",
            L"- ft_snippet: कमांड शॉर्टकट और Kubernetes YAML स्निपेट सहेजें, अपडेट करें, हटाएँ और एक्सपोर्ट करें।",
            L"- ft_k8s: Kubernetes YAML और kubeconfig जोड़ें/इम्पोर्ट करें, सक्रिय कॉन्टेक्स्ट बदलें, टर्मिनल में KUBECONFIG भेजें और इन्वेंट्री एक्सपोर्ट करें।",
            L"- ft_tunnel: SSH पोर्ट-फ़ॉरवर्डिंग टनल (-L, -R, -D SOCKS5) बनाएँ, हटाएँ, शुरू/बंद करें और स्थिति जाँचें।",
            L"- ft_db: SQLite, PostgreSQL, MySQL, SQL Server और ODBC प्रोफ़ाइल प्रबंधित करें; कनेक्शन जांचें, टेबल देखें और SQL चलाएँ।",
            L"- ft_workspace: चल रहे GUI में SSH, SFTP, Kubernetes, डेटाबेस या शेल टैब खोलें और व्यू बदलें।",
            L"- ft_pane_* / ft_swarm_spawn / ft_session_record: विज़ुअल पेन सूचीबद्ध करें, विभाजित करें, कमांड भेजें, आउटपुट पढ़ें, एजेंट प्रतीक्षा करें और सत्र रिकॉर्ड करें।",
            L"- ft_exec / ft_fs: लोकल, WSL, Docker, Kubernetes और SSH पर कमांड चलाएँ तथा फ़ाइलें पढ़ें/लिखें।",
            L"वर्तमान FullTerminal MCP सेटिंग्स:",
            L"सर्वर",
            L"मोड",
            L"केवल-पठन",
            L"पठन / लेखन",
            L"मानव स्वीकृति",
            L"ft_exec",
            L"ft_fs",
            L"K8s Exec/FS",
            L"चालू",
            L"बंद",
            L"कार्यप्रवाह और सुरक्षा नियम:",
            L"1. नया सर्वर, शॉर्टकट, K8s YAML/kubeconfig, टनल या डेटाबेस सेट करते समय उसे MCP टूल्स से सीधे FullTerminal में सहेजें।\n"
            L"2. केवल-पठन मोड लेखन रोकता है; मानव स्वीकृति चालू होने पर प्रत्येक बदलाव से पहले पुष्टि संवाद दिखता है।\n"
            L"3. पासवर्ड, पासफ़्रेज़, प्राइवेट कुंजी, kubeconfig टोकन या MCP Bearer टोकन कभी न दिखाएँ।",
            L"FullTerminal MCP सिस्टम खोज, SSH Vault/कुंजी निर्माण, स्निपेट, Kubernetes YAML/kubeconfig, SSH टनल, SQL डेटाबेस, पेन ऑर्केस्ट्रेशन और exec/fs के लिए 16 टूल देता है। संसाधनों को FullTerminal में सहेजें और गोपनीय जानकारी न दिखाएँ।",
            L"FullTerminal MCP क्लाइंट कॉन्फ़िगरेशन और टूल गाइड सहित स्थानीयकृत AI कनेक्शन प्रॉम्प्ट।",
            L"FullTerminal में नया सर्वर सेट करने का कार्यप्रवाह (SSH कुंजी निर्माण, वॉल्ट होस्ट, टनल/स्निपेट, GUI टैब)।",
            L"Kubernetes YAML/kubeconfig जोड़ने, कॉन्टेक्स्ट बदलने और टर्मिनल में KUBECONFIG भेजने का कार्यप्रवाह।",
            L"डेटाबेस प्रोफ़ाइल जोड़ने, स्कीमा देखने, SQL चलाने और डेटाबेस टैब खोलने का कार्यप्रवाह।",
            L"FullTerminal में सर्वर तैयार करें:\n1. `ft_vault` (`generate_key` और `add_host`) से कुंजी व होस्ट सहेजें।\n2. `ft_snippet` (`add`) से कमांड और `ft_tunnel` (`add`) से टनल जोड़ें।\n3. `ft_workspace` (`open_tab`) से SSH/SFTP टैब खोलें। गोपनीय डेटा प्रिंट न करें।",
            L"FullTerminal में Kubernetes कॉन्फ़िगर करें:\n1. `ft_k8s` (`add_yaml` / `import_file`) से YAML या kubeconfig जोड़ें।\n2. `set_active_kubeconfig` / `set_active_context` से कॉन्टेक्स्ट चुनें।\n3. `push_kubeconfig` से खुले टर्मिनलों में `KUBECONFIG` भेजें।",
            L"FullTerminal में डेटाबेस कॉन्फ़िगर करें:\n1. `ft_db` (`add_profile`) से प्रोफ़ाइल जोड़ें।\n2. कनेक्शन जाँचें (`test_connection`), टेबल देखें (`list_tables`, `describe_table`) या SQL चलाएँ (`query`)।\n3. `ft_workspace` (`open_tab`, `kind: \"database\"`) से डेटाबेस टैब खोलें।"
        }
    }};
    return packs;
}

const PromptLocalePack& PackFor(LangId lang) {
    return LocalePacks()[LangIndex(lang)];
}

} // namespace

LangId LangIdFromCode(const std::wstring& code) {
    std::wstring norm;
    for (wchar_t ch : code) {
        if (ch == L'-' || ch == L'_') break;
        if (!iswspace(ch)) norm.push_back(static_cast<wchar_t>(towlower(ch)));
    }
    const auto& langs = I18n::Languages();
    for (const auto& info : langs) {
        if (norm == info.code) {
            return info.id;
        }
    }
    return LangId::En;
}

const wchar_t* LangNativeName(LangId lang) {
    const auto& langs = I18n::Languages();
    const size_t idx = LangIndex(lang);
    return (idx < langs.size()) ? langs[idx].name : L"English";
}

McpPromptUiStrings GetMcpPromptUiStrings(LangId lang) {
    return PackFor(lang).ui;
}

std::wstring BuildAiConnectPrompt(const Settings& cfg, const std::wstring& exePath,
                                  LangId lang, bool includeSecrets) {
    const PromptLocalePack& p = PackFor(lang);
    const std::wstring resolvedExe = exePath.empty()
#if defined(_WIN32)
        ? L"FullTerminal.exe"
#else
        ? L"fullterminal"
#endif
        : exePath;
    const std::string escapedExe = EscapeJsonContent(WideToUtf8(resolvedExe));

    std::wstring tokenValue = L"<YOUR_MCP_TOKEN>";
    if (includeSecrets && !cfg.mcpToken.empty()) {
        tokenValue = cfg.mcpToken;
    }
    const std::string escapedToken = EscapeJsonContent(WideToUtf8(tokenValue));

    std::wostringstream out;
    out << p.intro << L"\n\n";
    out << p.configHeading << L"\n";

    if (cfg.mcpStdio || !cfg.mcpHttp) {
        out << p.stdioLabel << L"\n";
        out << L"```json\n"
            << L"{\n"
            << L"  \"mcpServers\": {\n"
            << L"    \"fullterminal\": {\n"
            << L"      \"command\": \"" << Utf8ToWide(escapedExe) << L"\",\n"
            << L"      \"args\": [\"--mcp\"]\n"
            << L"    }\n"
            << L"  }\n"
            << L"}\n"
            << L"```\n";
    }

    if (cfg.mcpHttp) {
        out << p.httpLabel << L"\n";
        out << L"```json\n"
            << L"{\n"
            << L"  \"mcpServers\": {\n"
            << L"    \"fullterminal\": {\n"
            << L"      \"url\": \"http://127.0.0.1:" << cfg.mcpPort << L"/mcp\",\n"
            << L"      \"headers\": {\n"
            << L"        \"Authorization\": \"Bearer " << Utf8ToWide(escapedToken) << L"\"\n"
            << L"      }\n"
            << L"    }\n"
            << L"  }\n"
            << L"}\n"
            << L"```\n";
    }

    out << L"\n" << p.capabilitiesHeading << L"\n"
        << p.capSystems << L"\n"
        << p.capVault << L"\n"
        << p.capSnippet << L"\n"
        << p.capK8s << L"\n"
        << p.capTunnel << L"\n"
        << p.capDb << L"\n"
        << p.capWorkspace << L"\n"
        << p.capPanes << L"\n"
        << p.capExecFs << L"\n\n";

    auto onOff = [&](bool v) -> const wchar_t* { return v ? p.onWord : p.offWord; };
    out << p.statusHeading << L"\n"
        << L"- " << p.statusServer << L": " << onOff(cfg.mcpEnabled)
        << L" | " << p.statusMode << L": " << (cfg.mcpReadOnly ? p.statusReadOnly : p.statusWritable)
        << L" | " << p.statusApproval << L": " << onOff(cfg.mcpApproval) << L"\n"
        << L"- " << p.statusPermRun << L": " << onOff(cfg.mcpAllowRun && !cfg.mcpReadOnly)
        << L" | " << p.statusPermFiles << L": " << onOff(cfg.mcpAllowFiles)
        << L" | " << p.statusPermK8s << L": " << onOff(cfg.mcpAllowK8s) << L"\n\n";

    out << p.rulesHeading << L"\n"
        << p.rulesBody;
    return out.str();
}

std::string BuildMcpInitializeInstructions(const Settings& cfg) {
    const LangId lang = LangIdFromCode(cfg.language);
    return WideToUtf8(PackFor(lang).initInstructions);
}

json::Value BuildMcpPromptsList(const Settings& cfg) {
    const LangId lang = LangIdFromCode(cfg.language);
    const PromptLocalePack& p = PackFor(lang);
    json::Value arr = json::Value::Array();

    auto addArg = [](json::Value& args, const char* name, const char* desc, bool req) {
        json::Value a = json::Value::Object();
        a["name"] = name;
        a["description"] = desc;
        a["required"] = req;
        args.push_back(a);
    };

    // 1. ft_connect_guide
    {
        json::Value item = json::Value::Object();
        item["name"] = "ft_connect_guide";
        item["description"] = WideToUtf8(p.descConnectGuide);
        json::Value args = json::Value::Array();
        addArg(args, "language", "Optional UI language code (en, tr, ru, uk, de, fr, es, it, pt, nl, pl, zh, ja, ko, ar, hi)", false);
        item["arguments"] = args;
        arr.push_back(item);
    }
    // 2. ft_setup_server
    {
        json::Value item = json::Value::Object();
        item["name"] = "ft_setup_server";
        item["description"] = WideToUtf8(p.descSetupServer);
        json::Value args = json::Value::Array();
        addArg(args, "host", "Optional server IP or hostname", false);
        addArg(args, "user", "Optional SSH username", false);
        addArg(args, "purpose", "Optional server role or group (e.g. prod, api, staging)", false);
        addArg(args, "language", "Optional language code", false);
        item["arguments"] = args;
        arr.push_back(item);
    }
    // 3. ft_setup_k8s
    {
        json::Value item = json::Value::Object();
        item["name"] = "ft_setup_k8s";
        item["description"] = WideToUtf8(p.descSetupK8s);
        json::Value args = json::Value::Array();
        addArg(args, "cluster", "Optional cluster or kubeconfig name", false);
        addArg(args, "namespace", "Optional target namespace", false);
        addArg(args, "language", "Optional language code", false);
        item["arguments"] = args;
        arr.push_back(item);
    }
    // 4. ft_setup_database
    {
        json::Value item = json::Value::Object();
        item["name"] = "ft_setup_database";
        item["description"] = WideToUtf8(p.descSetupDb);
        json::Value args = json::Value::Array();
        addArg(args, "engine", "Optional engine (sqlite, postgresql, mysql, sqlserver, odbc)", false);
        addArg(args, "name", "Optional database profile name", false);
        addArg(args, "language", "Optional language code", false);
        item["arguments"] = args;
        arr.push_back(item);
    }

    return arr;
}

bool GetMcpPrompt(const Settings& cfg, const std::string& name, const json::Value& arguments,
                  json::Value& outResult, std::string& outErr) {
    LangId lang = LangIdFromCode(cfg.language);
    if (arguments.is_object() && arguments["language"].is_string() && !arguments["language"].as_string().empty()) {
        lang = LangIdFromCode(Utf8ToWide(arguments["language"].as_string()));
    }
    const PromptLocalePack& p = PackFor(lang);

    std::string desc;
    std::wstring text;

    if (name == "ft_connect_guide") {
        desc = WideToUtf8(p.descConnectGuide);
        text = BuildAiConnectPrompt(cfg, CurrentExePath(), lang, false);
    } else if (name == "ft_setup_server") {
        desc = WideToUtf8(p.descSetupServer);
        text = p.setupServerBody;
        if (arguments.is_object()) {
            const std::string host = arguments["host"].as_string();
            const std::string user = arguments["user"].as_string();
            const std::string purpose = arguments["purpose"].as_string();
            if (!host.empty() || !user.empty() || !purpose.empty()) {
                text += L"\n\nContext:";
                if (!host.empty()) text += L" host=" + Utf8ToWide(host);
                if (!user.empty()) text += L" user=" + Utf8ToWide(user);
                if (!purpose.empty()) text += L" purpose=" + Utf8ToWide(purpose);
            }
        }
    } else if (name == "ft_setup_k8s") {
        desc = WideToUtf8(p.descSetupK8s);
        text = p.setupK8sBody;
        if (arguments.is_object()) {
            const std::string cluster = arguments["cluster"].as_string();
            const std::string ns = arguments["namespace"].as_string();
            if (!cluster.empty() || !ns.empty()) {
                text += L"\n\nContext:";
                if (!cluster.empty()) text += L" cluster=" + Utf8ToWide(cluster);
                if (!ns.empty()) text += L" namespace=" + Utf8ToWide(ns);
            }
        }
    } else if (name == "ft_setup_database") {
        desc = WideToUtf8(p.descSetupDb);
        text = p.setupDbBody;
        if (arguments.is_object()) {
            const std::string engine = arguments["engine"].as_string();
            const std::string dbName = arguments["name"].as_string();
            if (!engine.empty() || !dbName.empty()) {
                text += L"\n\nContext:";
                if (!engine.empty()) text += L" engine=" + Utf8ToWide(engine);
                if (!dbName.empty()) text += L" name=" + Utf8ToWide(dbName);
            }
        }
    } else {
        outErr = "Unknown prompt '" + name + "'. Valid: ft_connect_guide, ft_setup_server, ft_setup_k8s, ft_setup_database.";
        return false;
    }

    outResult = json::Value::Object();
    outResult["description"] = desc;
    json::Value messages = json::Value::Array();
    json::Value msg = json::Value::Object();
    msg["role"] = "user";
    json::Value content = json::Value::Object();
    content["type"] = "text";
    content["text"] = WideToUtf8(text);
    msg["content"] = content;
    messages.push_back(msg);
    outResult["messages"] = messages;
    return true;
}

} // namespace ft
