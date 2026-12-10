# AGENTS.md — MTJS (GRAIN) node

Рабочий снимок проекта для агента. Проект: C++/QuickJS блокчейн-нода.
Удалённая сборка: `<build-host>:~/mtjs` (`ssh <build-host> 'cd ~/mtjs && ...'`).

## Сборка и тесты
- C++ (локально на маке): `cd mtjs/src/build && make -j8`
- C++ (билд-хост, Linux): `ssh <build-host> 'cd ~/mtjs/src/build && make -j16'`
- TS контракты: `cd ~/mtjs/src/js/tsi && ./r.sh` (tsc -b)
- TS тесты: `cd ~/mtjs/src/js/ts && ./r.sh` (tsc -b)
- Полный регресс: `cd /tmp/regress && ./b_run-all.sh` (26 тестов)
- Кластер вручную: `cd /tmp/regress && ./restart2.sh` (10 нод, свежая БД), лог `cluster.log`
- Правки — в `mtjs/` (рабочая копия внутри workspace); сборка локальная на маке (`make -j8`).
  На маке нужны Homebrew-зависимости; CMakeLists добавляет `/opt/homebrew/{include,lib}` (if(APPLE)).
- Каждый тест с гранулами гонять на свежем кластере (иначе «x exists» из прошлого прогона).

### Тестовые ключи и genesis (НЕ в git — там приватные ключи)
В репозитории их нет (`.gitignore`). В чистом клоне сгенерировать:
```bash
cd mtjs/src/build && make -j8             # даст keygen_genesis (локально)
cd ../js/ts/dist
~/mtjs/src/build/bin/keygen_genesis --users 5 --nodes 10 \
  --out-genesis genesis.json --out-keys keys_test.json
cp genesis.json storage/ && cp keys_test.json storage/ && cp keys_test.json gym/
```
`storage/` и `gym/` — копией (не абсолютным симлинком: он машинно-зависимый).

## Ключевые конвенции
- `REF_getter<T>` — владение; `new ...`; `Refcountable(const char* nm)` без default-ctor.
- `TIME_mks` (мкс, поле `.v`), `TTL_mks`, `to_mks()`, `TIME_sec`; `iUtils->getNow()` = wall-clock µs.
- `epoch_current()` = `prev_block->blockInfo->heart_beat->new_epoch + 1` (детерминированно; у первого блока 0).
- Паттерн `getXNoCreateConst(...)` — const-доступ без создания (NodeMsgSource).
- `MUTEX_INSPECTOR`, `JSI_GetContextOpaque`/`JSI_SetContextOpaque` (контекст вызова).
- Снапшот/грязность: аксессор делает markDirty; `update_time` только монотонно (`t > _update_time`).
- `i128` — всегда явная инициализация `i128 x=i128(0);` (дефолт и так 0, но так не приходится перепроверять).
- **Правило по исключениям:** бросаем `CommonError` на **любую** нештатную ситуацию.
  В ходе отладки такие места разруливаются проверками, чтобы по факту исключение не
  срабатывало. Исключение дорогое, но оно и не должно происходить в норме.
- Каждому новому `throw` даём искомый маркер вида `@#NNN` (нумерация сквозная) —
  в редакторе ищется `@#4` и сразу видны все места.
- Штатные ожидания (идёт sync, `last` не выставлен, пустая цепочка) — лог + выход, не исключение.
- `data_cache_add(k, nullptr)` **запрещён** (бросает): флаг с null-ом молча не выставится.
  Флаги в кеше — только `MsgData::Integer(1)`.
- `REF_getter::operator->` в дебаге бросает на null: где ключ обязан быть — `[]` + `->`, а не `find` + проверки.
- `XTRY`/`XPASS` (`MUTEX_INSPECTOR_DEBUG`) — только на время поиска бага; именно они разматывают стек в лог.

## Типы целых и форматы
- **Натив (нода)**: value/consume_value/refund/fees/gas — `int64`; балансы/стейки/supply — `i128`.
- **Контракт (JSI)**: все целые — QuickJS `BigInt`.
- Граница `int64/i128 <-> BigInt` — только на входе/выходе JSI.
- `i128` в ioBuffer: zigzag + LEB128 (`put_i128`/`get_i128`), отдельно от int64 `put_PN`/`get_PN`.
- Гранула/эмит — один бинарный формат `[fmt: 0=CPY|1=ZSTD|2=LZ4][pack_jsi]`; ключи объекта отсортированы.
- Чтение гранул — только бинарь: `granule_unpack`/`unpack_jsi`; JSON-строки не принимаются.

## Свежие архитектурные решения
1. **CallContext** (`9d735db`): `ExecContext : Refcountable` (const `Mode` + const `now`)
   → `TxContext`/`TxViewContext`/`QueryContext`. tx/view: `now`=block_timestamp (чейн);
   query: `now`=wall-clock + отдельный `block_timestamp` (чейн, для `query.blockTimestamp`).
   Tx-only поля (roll/emits/value_ptr/fees/deleted_granules) только в `TxContext`.
2. **Живость** (`8c45a47`): `last_update` (TIME_mks) по подписанному alive-сету (пинг BLS).
   - PingRSP подписан BLS; полей `agg_alive_sig`/`alive_validators` в коде пока НЕТ
     (в `BlockAcceptedREQ` их нет) — пинг-серт в блоке ещё не реализован.
   - `mark_activity` (execute_block): alive-сет = `b.meta->committe_members` (детерминированный
     комитет из состояния, а НЕ `prev_block->node_validators` — иначе корни разъезжаются);
     для него → `activity._update_time` (GC) + `node.last_update` (кэш).
   - vne = `enabled && node_active`; `node_active`: `last_update==0` → true (sentinel «ещё не пинговал»),
     иначе `block_ts - last_update <= 60с`.
   - Лидер: `BlockMetaFull::leader()` = `committee_vne[round % n]`; в норме round=0 (лидер стабилен), ротация включается только при простое.
3. **Хранение** (`cdbe710`): контракт НЕ удаляет гранулы (deleteGranule убран).
   - Правило: «выставил TTL, нет активности → удалилось само».
   - Внутреннее удаление (GC по TTL, компакция, apply-diff) остаётся.
4. **BigInt в qjsi**: восстановлен из оригинального QuickJS (ядро `jsi_bigint_*`, конструктор,
   парсер литерала `Nn`, `JSI_AddIntrinsicBigInt`, класс `JSI_CLASS_BIG_INT`); `Number(bigint)` → int64.
5. **Пулы tx**: `AddTxREQ` кладёт tx в локальный пул и пушит лидеру по IP через `ForwardTxREQ`
   (`GetTxREQ` кэширует route к лидеру). Раньше tx мог не дойти (нода early-return в GetTxREQ).

## Длительный прогон (soak)
- `/tmp/regress/soak.sh` — стресс на сутки+: нагрузка (тесты по кругу) + мягкие
  рестарты (краш-восстановление) + контроль стола (blocks) и высот (chk_heights.js).
  Запуск: `cd /tmp/regress && nohup ./soak.sh &`; следить: `tail -f /tmp/regress/soak.log`.
- Высоты читаются `mtjs.get_state().block_height` (= new_epoch); при блок-продакшене
  нормальный разброс ±1 блок.

## Дальше (бэклог)
- clock-lag (`MTJS_CLOCK_LAG_US`) реализован; мульти-процесс soak (`restart_mp.sh`) — не заведён.
- Сортировка дерева рассылки по `last_update` — отложена (валила регресс).
- rpcService-сокеты (stale Session) — исторически отложено.
- `chk-state1`: `tx_count` состояния не растёт (ячейка состояния читается детачнутой).

## Текущий консенсус (ветка `new_consensus`)

Полное описание — в `CONSENSUS.md`. Ключевые инварианты:

- **Исполнение — чистая функция** от (состояние на `prev_root`, оффер, `hb`):
  `db_to_save_Z` чистится перед исполнением, дерево сверяется свёрткой с `prev_root`
  (при расхождении — перезагрузка корневой гранулы, иначе sync).
- **Одно исполнение на `(prev_root, round)`** — флаг `processed`; повторный
  `PushOfferCERT` не переисполняет блок.
- **Награды** — подписантам `PushOfferCERT` ∩ комитет; серт зафиксирован в
  `BlockInfo.offer_cert_hash`, поэтому набор детерминирован.
- **Приём голосов**: в серт попадают только подписанты со стейком >= `minstake`
  (`add_accepted`); дерево бродкаста при этом включает ВСЕ ноды.
- **Аттач** рассылают все валидаторы, дедуп per-node по хешу; отсутствие аттача —
  штатная ситуация (пропуск, не исключение).
- **Финальность** — `quorum_all` > 67% стейка всех нод.
- **Догон** — по `ValidateBlockCERT` (самодостаточен), проверка кворума по своему
  состоянию; инициатор запроса пока не сделан.

## Важное
- **`prev_block` — это `ValidateBlockCERT`** (внутри `BlockInfo`). Из него берутся только
  курсор (`prev_root_hash_Z()`) и эпоха; в исполнение он не попадает. (`BlockAccepted2REQ` удалён). Формат
  `...last_block...` в БД от этого изменился: состояние старых баз не читается,
  требуется сброс (`src/js/ts/dist/db*`, `storage/db*`).
- Тестовые leveldb (`src/js/ts/dist/db*`, `src/js/ts/dist/storage/db*`) — в `.gitignore`, не коммитить.
- Мусор (`rs.sh`, `apply_edit`, `*.tar`, `*.patch`, `dist/z`, `*.tsbuildinfo`) — не коммитить.
- **Никакого `git add -A` / `git add .`** — только явные пути пофайлово.
  Проект большой, а `.git` — ~5 МБ: мусор (leveldb, бинарники, ключи) не должен попасть в индекс.
