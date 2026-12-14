#ifndef XYJSON_TO_QUICKJS_HPP
#define XYJSON_TO_QUICKJS_HPP

#include <quickjs/quickjs.h>
#include <yyjson.h>
#include <string>
#include <vector>
#include <optional>
#include "bigint.h"
#include "yy_strict.h"

/**
 * @brief Класс для конвертации xyjson::Value в JSValue для QuickJS
 *
 * Этот класс обеспечивает рекурсивную конвертацию JSON данных из формата xyjson
 * в объекты JavaScript, понятные для движка QuickJS.
 */
class YYJsonToQuickJS {
private:
    JSContext* ctx;                    // Контекст QuickJS
    std::vector<std::string> errors;   // Хранилище ошибок конвертации

public:
    /**
     * @brief Конструктор
     * @param context Контекст QuickJS
     */
    YYJsonToQuickJS(JSContext* context) : ctx(context) {}

    /**
     * @brief Получить список ошибок
     * @return Вектор строк с сообщениями об ошибках
     */
    const std::vector<std::string>& getErrors() const {
        return errors;
    }

    /**
     * @brief Очистить список ошибок
     */
    void clearErrors() {
        errors.clear();
    }

    /**
     * @brief Основная функция конвертации xyjson::Value в JSValue
     * @param val Значение xyjson для конвертации
     * @return JSValue - объект JavaScript или JS_EXCEPTION при ошибке
     */
    JSValue convert(yyjson_val* val);

private:
    /**
     * @brief Конвертация JSON объекта
     * @param val Указатель на yyjson_val (объект)
     * @return JSValue - объект JavaScript
     */
    JSValue convertObject(yyjson_val* val);

    /**
     * @brief Конвертация JSON массива
     * @param val Указатель на yyjson_val (массив)
     * @return JSValue - массив JavaScript
     */
    JSValue convertArray(yyjson_val* val);

    /**
     * @brief Конвертация JSON строки
     * @param val Указатель на yyjson_val (строка)
     * @return JSValue - строка JavaScript
     */
    JSValue convertString(yyjson_val* val);

    /**
     * @brief Конвертация JSON числа
     * @param val Указатель на yyjson_val (число)
     * @return JSValue - число JavaScript
     */
    JSValue convertNumber(yyjson_val* val);

    /**
     * @brief Конвертация JSON булевого значения
     * @param val Указатель на yyjson_val (булево)
     * @return JSValue - булево JavaScript
     */
    JSValue convertBoolean(yyjson_val* val);

    /**
     * @brief Добавить ошибку в список
     * @param message Текст ошибки
     */
    void addError(const std::string& message) {
        errors.push_back(message);
    }
};
inline std::optional<std::string> yy_get_string(yyjson_val *params, const char *key, std::string& out)
{
    auto _name=yyjson_obj_get(params,key);
    if(!_name)
        return "param '"+(std::string)key+"' must be specified";

    if(!yyjson_is_str(_name))
        return "'"+(std::string)key+"' must be string";
    out= yyjson_get_str(_name);
    return std::nullopt;

}
/// Целый параметр tx в [lo, hi]; правила разбора — yy_parse_int64 (yy_strict.h).
inline std::optional<std::string> yy_get_int64_t(yyjson_val *params, const char *key, int64_t& out,
                                                 int64_t lo, int64_t hi)
{
    return yy_parse_int64(yyjson_obj_get(params,key), key, out, lo, hi);
}

#endif // XYJSON_TO_QUICKJS_HPP
