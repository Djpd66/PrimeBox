# OpenPlatter — Serwer aktualizacji (`https://djpd.pl/openplatter/update.php`)

Prosty serwer aktualizacji działający wyłącznie na **PHP 7.4+/8.x + SQLite3 + lokalnym katalogu `files/`** (bez dodatkowych baz danych i bibliotek).

## Wdrożenie (3 kroki)
1. Wgraj plik `update.php` do katalogu `public_html/openplatter/` na serwerze `djpd.pl`.
2. Upewnij się, że katalog `openplatter/` jest zapisywalny dla PHP (skrypt sam utworzy `update.db` oraz `files/`).
3. Otwórz `https://djpd.pl/openplatter/update.php`, ustaw hasło administratora (albo ustaw zmienną środowiskową `PP_UPDATE_ADMIN_PASS`) i wgraj archiwum `.tar.gz` nowej wersji.

## Endpointy
- `GET ?action=check&current=1.0.0` — zwraca JSON z najnowszą wersją, SHA-256, rozmiarem, opisem zmian i linkiem do pobrania.
- `GET ?action=download&version=1.1` — bezpiecznie wysyła archiwum z katalogu `files/` i zlicza pobrania w SQLite.
