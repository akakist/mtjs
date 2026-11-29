# GC (сборка мусора) в Grain

Как данные исчезают из состояния. Удаление двухфазное: **логическое** (тумбстоун)
и **физическое** (компакция). Это нужно, чтобы удаление было детерминированным
(одинаковым на всех нодах), выразимым в дельта-синке и не ломало структуру дерева.

## Три независимых механизма

| Механизм | Что удаляет | Кто запускает |
|---|---|---|
| Тумбстоун `bc_deleted` | любую ячейку гранулы | любая tx (через `deleteGranule`) |
| Компакция | старые тумбстоуны + пустые родители | лидер, tx `compact` |
| Явный GC | activity по списку dbid | контракт, tx `gc` |

## 1. Логическое удаление: тумбстоун

`deleteGranule(data_base* g, Rollback* roll, _db_to_save& db_dump, TIME_mks block_timestamp)`
(`bc_tools/cellable.cpp`):

1. Берётся родительская ячейка гранулы: `auto cell = g ? g->parent : nullptr`.
2. Если уже `bc_deleted` — выход (идемпотентно).
3. `cell->markDirty(block_timestamp)` — в `Rollback` сохранится старый буфер.
4. `cell->payload_ctor_idx = hsh::bc_deleted; cell->data = nullptr;`
5. `db_dump.add(cell->getDbId(), cell->getBuffer_mx());`

Особенности:

- **Время удаления** хранится в `last_block_timestamp` (его выставляет `setDirty__`),
  отдельных полей у ячейки не появляется.
- **Структура дерева не меняется** — удаление выразимо в дельта-синке: ноды видят
  новый буфер с `bc_deleted` и тем же путём.
- **Физически** ячейка не удаляется: её вычистит компакция по `last_block_timestamp`.
- Тумбстоун можно перезаписать: `cells::...OrCreate` при виде `bc_deleted` делает
  `data = nullptr` и создаёт payload заново (`cells.cpp:291, 377, 440, 522, 599, 636, 673, 712, 775`).

## 2. Физическое удаление: компакция

### Порог `compact_before_ts`

В `bc_state` есть `TIME_mks compact_before_ts` — «всё, что `bc_deleted` и старше
этого порога, можно удалять физически». Плюс `state_gen` — счётчик компакционных tx.

### Tx `compact`

`execute_compact(yyjson_val* params, ...)` (`grain/node/tr_exec.cpp`):

Параметры:

- `retention` (мкс, обязателен, `> 0`) — сколько хранить тумбстоуны;
- `max_items` (по умолчанию 1000) — ограничение на батч.

Алгоритм:

1. `cutoff = block_timestamp - retention` (время берётся из блока, а не из локальных
   часов — иначе ноды разъедутся).
2. Если `cutoff <= 0` — ошибка (retention больше времени чейна).
3. `prune_tombstones(root, db, cutoff, remaining=max_items, dels, block_ts, roll)`.
4. `complete = (remaining > 0)` — обошли всё дерево до `cutoff`.
5. Если `complete` — `compact_before_ts = cutoff`.
6. `state_gen++`.
7. Эмит `compact` с `{deleted, complete, gen, cutoff}` — по нему инструмент решает,
   нужен ли ещё батч.

### `prune_tombstones`

`prune_tombstones(Cellable* node, IDatabase* db, TIME_mks cutoff, int64_t& remaining,
                  std::vector<std::string>& out, TIME_mks block_ts, Rollback* roll)`
(`tr_exec.cpp:585`):

- обход DFS по `children_hashes` (ключи копируются заранее — во время обхода словарь
  меняется);
- для каждого ребёнка:
  - рекурсия;
  - `remove = true`, если `payload_ctor_idx == hsh::bc_deleted && last_block_timestamp <= cutoff`
    (старый тумбстоун);
  - `remove = true`, если `children_hashes.empty() && !data.valid()` (пустой родитель);
  - при удалении: `out.push_back(getDbId())`, удаление из `children_hashes`/
    `children_ptrs`, `markDirty(block_ts)`, `remaining--`;
- `remaining` — бюджет батча; при исчерпании обход прекращается.

Удаление из дерева = удаление ссылки у родителя; сам лист при этом просто не
попадает в новый корень. Это и есть физическая чистка.

## 3. Синхронизация и старые тумбстоуны

При синке (`grain/node/sync.cpp:178`) нода может получить состояние, в котором
`compact_before_ts` уже ушёл вперёд. Тогда после загрузки пачки вызывается
`prune_tombstones` по `compact_before_ts` из состояния — т.е. нода подчищает
тумбстоуны, которые лидер уже физически удалил. Результат — `pruned`.

`sync_old_cutoff` (`nodeService.cpp:1054`) запоминает порог на момент старта синка.

## 4. Явный GC: tx `gc`

`execute_gc(...)` (`tr_exec.cpp`) — отдельный механизм, не про тумбстоуны, а про
**activity**. Права: только эмиттер (`v->emitters_bin` должен содержать отправителя).

- `items` — массив hex-dbid (32 байта);
- для каждого: `cells::getByDbIdNoCreate`, если `payload_ctor_idx == hsh::bc_activity` —
  `gc_activity_apply(...)`, иначе `skipped`;
- считает `applied/skipped` и разбивку `gc_granule/gc_contract/gc_node/gc_address`;
- эмитит `gc` с агрегатом.

Важно: `now = max(block_timestamp, getNow())` — чтобы не удалять «свежее» относительно
реального времени.

## 5. Activity и TTL

`bc_activity` (`bc_tools/bc_activity.h`) — запись о последней активности сущности:

```cpp
std::string name_;              // имя контракта
std::set<std::string> dbid;     // связанные granule dbid
TIME_mks _update_time;          // момент последней активности
TTL_mks ttl;
```

Ключ: `getActivityPath(granule_dbid)` = `getPathFromHash(blake2b_hash(granule_dbid + "activity"))`
— обычный лист в том же меркл-дереве (4-уровневый путь).

Жизненный цикл:

- `getActivityOrCreate` — создаёт/пересоздаёт (если тумбстоун или чужой тип),
  ставит `dbid = additional ∪ {granule_dbid}`, `_update_time = block_timestamp`, `ttl`;
- `getActivityNoCreate` / `getActivityNoCreateConst` — чтение;
- `update_time(t)` — только монотонно (`t > _update_time`), markDirty делает аксессор.

TTL не удаляет сам — он задаёт, когда запись считается устаревшей; физически
её уносит компакция (или явный `gc`).

## Инварианты

1. **Удаление детерминировано**: `cutoff` считается от `block_timestamp`, а не от
   локальных часов.
2. **Структура дерева не меняется при логическом удалении** — иначе удаление не
   выразить в дельта-синке.
3. **Физическое удаление — только по `compact_before_ts`**, который двигается
   только полностью завершённым батчем (`complete`).
4. **`bc_deleted` перезаписываем**: `...OrCreate` пересоздаёт payload, тумбстоун
   не «залипает».
5. **TTL — это политика, а не удаление**: запись с истёкшим TTL остаётся, пока её
   не уберёт компакция.

## Открытые вопросы

- Кто и как часто запускает `compact` (сейчас — внешний инструмент по эмиту
  `complete`)?
- Нужен ли `compact` для activity отдельно от общего prune?
- Как вести себя с тумбстоунами, которые старше `compact_before_ts`, но ещё не
  удалены (сейчас — подчищаются при синке).
