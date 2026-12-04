#!/bin/sh

CONFIG=/app/bank-client.ini
MIGRATOR=/usr/local/bin/bank-client-db-migrate
APP=/usr/local/bin/bank-client

pause() {
  printf '\nНажмите Enter, чтобы вернуться в меню...'
  read -r _
}

while true; do
  printf '\033[2J\033[H'
  printf '=== Bank Client ===\n\n'
  printf '1 — Запустить банковское приложение\n'
  printf '2 — Проверить версию базы данных\n'
  printf '3 — Запустить миграцию базы данных\n'
  printf '0 — Выход\n\n'
  printf 'Выбор: '
  read -r choice || exit 0

  case "$choice" in
    1)
      "$APP" --config "$CONFIG"
      pause
      ;;
    2)
      "$MIGRATOR" --config "$CONFIG" --check
      pause
      ;;
    3)
      printf '\nВНИМАНИЕ: мигратор может изменить структуру и данные базы.\n'
      printf 'Продолжайте только если резервная копия базы готова и миграции проверены.\n'
      printf 'Для подтверждения введите MIGRATE: '
      read -r confirmation
      if [ "$confirmation" = "MIGRATE" ]; then
        "$MIGRATOR" --config "$CONFIG"
      else
        printf '\nЗапуск отменён.\n'
      fi
      pause
      ;;
    0)
      exit 0
      ;;
    *)
      printf '\nНеизвестный пункт меню.\n'
      pause
      ;;
  esac
done
