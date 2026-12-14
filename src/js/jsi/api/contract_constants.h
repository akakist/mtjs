#pragma once
static constexpr int MAX_CALL_DEPTH = 64;
static constexpr int MAX_SERIALIZE_DEPTH = 32;
// Вложенность значения в бинарном формате (pack_jsi/unpack_jsi, pack_yyjson).
// Обход рекурсивный, по нативному стеку: без лимита o.self=o в контракте или
// [[[...]]] в params tx/запроса переполняет стек и роняет процесс.
static constexpr int MAX_PACK_DEPTH = 64;
static constexpr size_t MAX_GRANULE_SIZE = 10 * 1024;
static constexpr size_t MAX_CONTRACT_STACK = 64 * 1024;
static constexpr int64_t MAX_GRANULE_TTL = 10LL * 365 * 24 * 3600;   // 315360000 (10 лет)
static constexpr int64_t MAX_VIEW_TIMEOUT_SEC = 30;   // legacy: больше не используется

// Лимит исполнения для вью/query без газа: число тиков интерпретатора.
// Нода и лайт-нода исполняют query локально, поэтому лимит обязателен,
// иначе while(true){} подвешивает устройство. Позже — параметр конфига.
#ifndef MTJS_VIEW_MAX_TICKS
#define MTJS_VIEW_MAX_TICKS 10000000LL
#endif

// Лимит исполнения кода верхнего уровня контракта при загрузке (тики, без газа:
// загрузка идёт только при промахе кеша, у разных нод по-разному, газом её не
// списать). Подсчёт тиков детерминирован: свежий контекст, тот же код.
// 500k тиков ~ 50-70 мс на M-серии; верхний уровень реальных контрактов —
// единицы тиков (registerMethod/registerView).
#ifndef MTJS_LOAD_MAX_TICKS
#define MTJS_LOAD_MAX_TICKS 500000LL
#endif
