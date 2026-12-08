#ifndef LIMBUS_TRANSLATION_RUNTIME_H
#define LIMBUS_TRANSLATION_RUNTIME_H

void configure_limbus_translation_runtime(const char *active_index_pointer);
void activate_limbus_translation_lifecycle_hook();
void on_limbus_translation_library_loaded(const char *name, void *handle);
void probe_limbus_translation_runtime(const char *library_path);

#include <stddef.h>

/**
 * 将最近几次汉化文本替换（阶段、原文前缀、译文前缀）写入 out，供崩溃取证使用。
 * 仅读取固定大小的静态缓冲，不分配内存、不加锁，可在信号处理函数中调用。
 * @return 写入的字节数（不含结尾 '\0'）。
 */
size_t format_limbus_translation_recent(char *out, size_t capacity);

#endif
