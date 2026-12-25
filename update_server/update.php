<?php
/**
 * OpenPlatter OTA Update Server — Standalone PHP + SQLite3 + local files/
 * Deploy to: https://djpd.pl/openplatter/update.php
 *
 * Requirements: PHP 7.4+ / 8.x with sqlite3 extension enabled.
 * Zero external libraries or databases — creates update.db & files/ automatically.
 *
 * Endpoints:
 *   GET  ?action=check&current=1.0.0          -> JSON update check
 *   GET  ?action=download&version=1.1       -> Safe file download + counter
 *   GET  (no action)                        -> Web status page & admin upload UI
 *   POST action=claim|login|logout|upload   -> Admin release management
 */
declare(strict_types=1);

header('X-Content-Type-Options: nosniff');
header('Referrer-Policy: same-origin');

$BASE_DIR  = __DIR__;
$FILES_DIR = $BASE_DIR . '/files';
$DB_PATH   = $BASE_DIR . '/update.db';
$MAX_BYTES = 128 * 1024 * 1024; /* 128 MB max release archive */

if (!is_dir($FILES_DIR)) {
    @mkdir($FILES_DIR, 0750, true);
}

$db = new SQLite3($DB_PATH);
$db->busyTimeout(4000);
$db->exec('CREATE TABLE IF NOT EXISTS releases (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    version TEXT NOT NULL UNIQUE,
    filename TEXT NOT NULL,
    sha256 TEXT NOT NULL,
    size_bytes INTEGER NOT NULL,
    changelog TEXT NOT NULL DEFAULT "",
    downloads INTEGER NOT NULL DEFAULT 0,
    created_at TEXT NOT NULL
)');
$db->exec('CREATE TABLE IF NOT EXISTS config (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
)');

function h(string $s): string {
    return htmlspecialchars($s, ENT_QUOTES, 'UTF-8');
}

function get_cfg(SQLite3 $db, string $key): string {
    $st = $db->prepare('SELECT value FROM config WHERE key = :k');
    $st->bindValue(':k', $key, SQLITE3_TEXT);
    $row = $st->execute()->fetchArray(SQLITE3_ASSOC);
    return $row ? (string)$row['value'] : '';
}

function set_cfg(SQLite3 $db, string $key, string $val): void {
    $st = $db->prepare('INSERT INTO config(key, value) VALUES(:k, :v)
                        ON CONFLICT(key) DO UPDATE SET value = excluded.value');
    $st->bindValue(':k', $key, SQLITE3_TEXT);
    $st->bindValue(':v', $val, SQLITE3_TEXT);
    $st->execute();
}

function get_latest_release(SQLite3 $db): ?array {
    $res = $db->query('SELECT * FROM releases ORDER BY id DESC');
    $best = null;
    while ($row = $res->fetchArray(SQLITE3_ASSOC)) {
        if ($best === null || version_compare((string)$row['version'], (string)$best['version'], '>')) {
            $best = $row;
        }
    }
    return $best;
}

function valid_version(string $v): bool {
    return (bool)preg_match('/^[0-9]+(\.[0-9]+){1,3}$/', $v);
}

function self_base_url(): string {
    $xfp = strtolower((string)($_SERVER['HTTP_X_FORWARDED_PROTO'] ?? ''));
    $https = (!empty($_SERVER['HTTPS']) && $_SERVER['HTTPS'] !== 'off') || $xfp === 'https';
    $host = preg_replace('/[^a-zA-Z0-9.\-:]/', '', (string)($_SERVER['HTTP_HOST'] ?? 'djpd.pl'));
    if ($host === '') $host = 'djpd.pl';
    $script = str_replace('\\', '/', (string)($_SERVER['SCRIPT_NAME'] ?? '/openplatter/update.php'));
    $scheme = ($https || $host === 'djpd.pl') ? 'https' : 'http';
    return $scheme . '://' . $host . $script;
}

/* ---- Public JSON API: ?action=check&current=1.0.0 ---- */
$action = (string)($_GET['action'] ?? $_POST['action'] ?? '');

if ($action === 'check') {
    header('Content-Type: application/json; charset=utf-8');
    $current = trim((string)($_GET['current'] ?? '0.0'));
    if (!valid_version($current)) $current = '0.0';
    $latest = get_latest_release($db);
    if (!$latest) {
        echo json_encode([
            'current' => $current,
            'latest' => $current,
            'update_available' => false,
            'message' => 'Brak opublikowanych wydan w bazie SQLite.',
        ], JSON_UNESCAPED_SLASHES);
        exit;
    }
    $lv = (string)$latest['version'];
    $avail = version_compare($lv, $current, '>');
    $dl_url = self_base_url() . '?action=download&version=' . rawurlencode($lv);
    echo json_encode([
        'current' => $current,
        'latest' => $lv,
        'update_available' => $avail,
        'filename' => (string)$latest['filename'],
        'size_bytes' => (int)$latest['size_bytes'],
        'sha256' => (string)$latest['sha256'],
        'changelog' => (string)$latest['changelog'],
        'created_at' => (string)$latest['created_at'],
        'download_url' => $dl_url,
    ], JSON_UNESCAPED_SLASHES);
    exit;
}

/* ---- Safe Package Download: ?action=download&version=1.1 ---- */
if ($action === 'download') {
    $ver = trim((string)($_GET['version'] ?? ''));
    if (!valid_version($ver)) {
        http_response_code(400);
        exit('Nieprawidlowa wersja');
    }
    $st = $db->prepare('SELECT * FROM releases WHERE version = :v LIMIT 1');
    $st->bindValue(':v', $ver, SQLITE3_TEXT);
    $rel = $st->execute()->fetchArray(SQLITE3_ASSOC);
    if (!$rel) {
        http_response_code(404);
        exit('Nie znaleziono wydania');
    }
    $fname = basename((string)$rel['filename']);
    $baseReal = realpath($FILES_DIR);
    $targetReal = realpath($FILES_DIR . '/' . $fname);
    if (!$baseReal || !$targetReal || strpos($targetReal, $baseReal . DIRECTORY_SEPARATOR) !== 0 || !is_file($targetReal)) {
        http_response_code(404);
        exit('Plik pakietu niedostepny');
    }
    $upd = $db->prepare('UPDATE releases SET downloads = downloads + 1 WHERE id = :id');
    $upd->bindValue(':id', (int)$rel['id'], SQLITE3_INTEGER);
    $upd->execute();

    header('Content-Type: application/gzip');
    header('Content-Disposition: attachment; filename="' . $fname . '"');
    header('Content-Length: ' . filesize($targetReal));
    readfile($targetReal);
    exit;
}

/* ---- Admin Session & Auth (env var PP_UPDATE_ADMIN_PASS or first-run claim) ---- */
session_set_cookie_params([
    'lifetime' => 0,
    'path' => '/',
    'httponly' => true,
    'samesite' => 'Strict',
    'secure' => (!empty($_SERVER['HTTPS']) && $_SERVER['HTTPS'] !== 'off'),
]);
session_start();
if (empty($_SESSION['csrf'])) {
    $_SESSION['csrf'] = bin2hex(random_bytes(24));
}

$envPass = getenv('PP_UPDATE_ADMIN_PASS');
$storedHash = get_cfg($db, 'admin_hash');
$needsClaim = ($envPass === false || $envPass === '') && $storedHash === '';
$msg = '';
$err = '';

if ($_SERVER['REQUEST_METHOD'] === 'POST') {
    $tok = (string)($_POST['csrf'] ?? '');
    if (!hash_equals((string)$_SESSION['csrf'], $tok)) {
        $err = 'Nieprawidlowy token bezpieczenstwa (CSRF).';
    } elseif ($action === 'claim' && $needsClaim) {
        $np = (string)($_POST['password'] ?? '');
        if (strlen($np) < 8) {
            $err = 'Haslo administratora musi miec co najmniej 8 znakow.';
        } else {
            set_cfg($db, 'admin_hash', password_hash($np, PASSWORD_DEFAULT));
            $storedHash = get_cfg($db, 'admin_hash');
            $needsClaim = false;
            session_regenerate_id(true);
            $_SESSION['pp_admin'] = true;
            $msg = 'Utworzono haslo administratora. Panel zostal zablokowany przed przejeciem.';
        }
    } elseif ($action === 'login') {
        $pw = (string)($_POST['password'] ?? '');
        $ok = false;
        if ($envPass !== false && $envPass !== '') {
            $ok = hash_equals($envPass, $pw);
        } elseif ($storedHash !== '') {
            $ok = password_verify($pw, $storedHash);
        }
        if ($ok) {
            session_regenerate_id(true);
            $_SESSION['pp_admin'] = true;
            $msg = 'Zalogowano pomyslnie.';
        } else {
            $err = 'Bledne haslo administratora.';
        }
    } elseif ($action === 'logout') {
        $_SESSION = [];
        session_destroy();
        header('Location: ' . self_base_url());
        exit;
    } elseif ($action === 'upload' && !empty($_SESSION['pp_admin'])) {
        $ver = trim((string)($_POST['version'] ?? ''));
        $log = trim((string)($_POST['changelog'] ?? ''));
        if (!valid_version($ver)) {
            $err = 'Podaj poprawna wersje (np. 1.1 lub 1.2.0).';
        } elseif (empty($_FILES['pkg']) || $_FILES['pkg']['error'] !== UPLOAD_ERR_OK) {
            $err = 'Nie udalo sie przeslac pliku pakietu.';
        } elseif ((int)$_FILES['pkg']['size'] <= 0 || (int)$_FILES['pkg']['size'] > $MAX_BYTES) {
            $err = 'Nieprawidlowy rozmiar pliku (limit 128 MB).';
        } else {
            $orig = (string)$_FILES['pkg']['name'];
            if (!preg_match('/\.tar\.gz$/i', $orig)) {
                $err = 'Dozwolone sa wylacznie archiwa .tar.gz.';
            } else {
                $safeName = 'openplatter-' . $ver . '.tar.gz';
                $dest = $FILES_DIR . '/' . $safeName;
                if (!move_uploaded_file((string)$_FILES['pkg']['tmp_name'], $dest)) {
                    $err = 'Nie mozna zapisac pliku w katalogu files/.';
                } else {
                    $sha = hash_file('sha256', $dest) ?: '';
                    $sz  = (int)filesize($dest);
                    $st = $db->prepare('INSERT INTO releases(version, filename, sha256, size_bytes, changelog, created_at)
                                        VALUES(:v, :f, :h, :s, :c, :d)
                                        ON CONFLICT(version) DO UPDATE SET
                                          filename=excluded.filename, sha256=excluded.sha256,
                                          size_bytes=excluded.size_bytes, changelog=excluded.changelog,
                                          created_at=excluded.created_at');
                    $st->bindValue(':v', $ver, SQLITE3_TEXT);
                    $st->bindValue(':f', $safeName, SQLITE3_TEXT);
                    $st->bindValue(':h', $sha, SQLITE3_TEXT);
                    $st->bindValue(':s', $sz, SQLITE3_INTEGER);
                    $st->bindValue(':c', substr($log, 0, 500), SQLITE3_TEXT);
                    $st->bindValue(':d', gmdate('Y-m-d H:i:s'), SQLITE3_TEXT);
                    $st->execute();
                    $msg = 'Opublikowano wydanie v' . $ver . ' (SHA-256: ' . substr($sha, 0, 12) . '...).';
                }
            }
        }
    }
}

$releases = [];
$rq = $db->query('SELECT * FROM releases ORDER BY id DESC');
while ($row = $rq->fetchArray(SQLITE3_ASSOC)) {
    $releases[] = $row;
}
$isAdmin = !empty($_SESSION['pp_admin']);
?>
<!DOCTYPE html>
<html lang="pl">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>OpenPlatter — Serwer Aktualizacji (djpd.pl)</title>
<style>
  body{margin:0;background:#06080c;color:#e6edf7;font-family:system-ui,-apple-system,sans-serif;line-height:1.5}
  .wrap{max-width:860px;margin:32px auto;padding:0 18px}
  .card{background:#11151d;border:1px solid #263042;border-radius:6px;padding:20px;margin-bottom:18px}
  h1{margin:0 0 6px;font-size:24px;color:#fff} .sub{color:#00b8ff;font-size:14px;margin-bottom:10px}
  .muted{color:#8fa0ba;font-size:13px}
  table{width:100%;border-collapse:collapse;font-size:13px;margin-top:10px}
  th,td{padding:9px 8px;border-bottom:1px solid #1f2836;text-align:left;vertical-align:top}
  th{color:#8fa0ba;font-weight:600}
  a.btn,button{display:inline-block;background:#0077cc;color:#fff;border:0;border-radius:4px;padding:8px 14px;font-weight:600;text-decoration:none;cursor:pointer;font-size:13px}
  button.sec{background:#232b3a;color:#cfd9e8}
  input,textarea{width:100%;box-sizing:border-box;background:#0a0d12;color:#fff;border:1px solid #2c384d;border-radius:4px;padding:8px 10px;margin:6px 0 12px;font-size:13px}
  .ok{background:#0e3a2b;border:1px solid #1fa971;color:#8ef2c5;padding:10px;border-radius:4px;margin-bottom:14px}
  .err{background:#3c1319;border:1px solid #e5484d;color:#ffadb0;padding:10px;border-radius:4px;margin-bottom:14px}
  code{background:#0a0d12;padding:2px 6px;border-radius:3px;color:#00c2ff;font-size:12px}
</style>
</head>
<body>
<div class="wrap">
  <div class="card">
    <h1>OpenPlatter — Serwer Aktualizacji OTA</h1>
    <div class="sub">by DJPD66 &bull; PHP + SQLite3 + katalog <code>files/</code></div>
    <p class="muted">Endpoint sprawdzania dla konsoli Denon Prime 4 Gen 1:<br>
      <code><?= h(self_base_url()) ?>?action=check&amp;current=1.0.0</code></p>
  </div>

  <?php if ($msg): ?><div class="ok"><?= h($msg) ?></div><?php endif; ?>
  <?php if ($err): ?><div class="err"><?= h($err) ?></div><?php endif; ?>

  <div class="card">
    <h2 style="margin:0 0 8px;font-size:17px">Opublikowane wersje</h2>
    <?php if (!$releases): ?>
      <p class="muted">Brak wgranych paczek. Zaloguj sie ponizej i wgraj pierwsze archiwum <code>.tar.gz</code>.</p>
    <?php else: ?>
      <table>
        <thead><tr><th>Wersja</th><th>Zmiany</th><th>Rozmiar</th><th>Pobran</th><th>SHA-256</th><th></th></tr></thead>
        <tbody>
        <?php foreach ($releases as $r): ?>
          <tr>
            <td><strong>v<?= h((string)$r['version']) ?></strong><br><span class="muted"><?= h((string)$r['created_at']) ?></span></td>
            <td><?= h((string)$r['changelog']) ?></td>
            <td><?= h(number_format(((int)$r['size_bytes']) / 1048576, 2)) ?> MB</td>
            <td><?= (int)$r['downloads'] ?></td>
            <td><code><?= h(substr((string)$r['sha256'], 0, 12)) ?>&hellip;</code></td>
            <td><a class="btn" href="?action=download&amp;version=<?= h(rawurlencode((string)$r['version'])) ?>">Pobierz</a></td>
          </tr>
        <?php endforeach; ?>
        </tbody>
      </table>
    <?php endif; ?>
  </div>

  <div class="card">
    <h2 style="margin:0 0 10px;font-size:17px">Panel administratora</h2>
    <?php if ($needsClaim): ?>
      <p class="muted">Pierwsze uruchomienie: ustaw haslo administratora (min. 8 znakow), aby zabezpieczyc wgrywanie nowych wersji.</p>
      <form method="post">
        <input type="hidden" name="csrf" value="<?= h((string)$_SESSION['csrf']) ?>">
        <input type="hidden" name="action" value="claim">
        <label>Nowe haslo administratora</label>
        <input type="password" name="password" minlength="8" required>
        <button type="submit">Ustaw haslo i zaloguj</button>
      </form>
    <?php elseif (!$isAdmin): ?>
      <form method="post">
        <input type="hidden" name="csrf" value="<?= h((string)$_SESSION['csrf']) ?>">
        <input type="hidden" name="action" value="login">
        <label>Haslo administratora</label>
        <input type="password" name="password" required>
        <button type="submit">Zaloguj</button>
      </form>
    <?php else: ?>
      <form method="post" enctype="multipart/form-data">
        <input type="hidden" name="csrf" value="<?= h((string)$_SESSION['csrf']) ?>">
        <input type="hidden" name="action" value="upload">
        <label>Numer wersji (np. 1.1 lub 1.2.0)</label>
        <input type="text" name="version" pattern="[0-9]+(\.[0-9]+){1,3}" placeholder="1.1" required>
        <label>Opis zmian (changelog)</label>
        <textarea name="changelog" rows="3" maxlength="500" placeholder="Poprawki wydajnosci, nowe FX..."></textarea>
        <label>Archiwum aktualizacji (.tar.gz)</label>
        <input type="file" name="pkg" accept=".gz,application/gzip" required>
        <button type="submit">Opublikuj wydanie</button>
      </form>
      <form method="post" style="margin-top:10px">
        <input type="hidden" name="csrf" value="<?= h((string)$_SESSION['csrf']) ?>">
        <input type="hidden" name="action" value="logout">
        <button type="submit" class="sec">Wyloguj</button>
      </form>
    <?php endif; ?>
  </div>
</div>
</body>
</html>
