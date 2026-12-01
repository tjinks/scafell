//
//  utf8.c
//  scafell
//
//  Created by Tony on 21/06/2025.
//

#include <memory.h>
#include "str.h"
#include "ucdb.h"
#include "osdefs.h"
#include "err_handling.h"

#define CMP(a, b) ((a) < (b) ? -1 : ((a) > (b) ? 1 : 0))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

static const int INITIAL_STRING_SIZE = 16;
static const int INITIAL_STRINGLIST_SIZE = 16;

const SCF_ASCII(SCF_ASCII_NULL, 0);

static noreturn void unsupported_encoding(scf_err_context *ec) {
    scf_raise_error(scf_err_info_create(SCF_INVALID_STRING_OPERATION, "Unsupported character encoding"), ec);
}

static noreturn void decoding_failure(scf_encoding enc, scf_err_context *ec) {
    const char *msg = "";
    switch (enc) {
        case SCF_UTF8:
            msg = "UTF8 decoding failure";
            break;
        case SCF_UTF16_BE:
        case SCF_UTF16_LE:
            msg = "UTF16 decoding failure";
            break;
        default:
            unsupported_encoding(ec);
    }
    
    scf_raise_error(scf_err_info_create(SCF_INVALID_STRING_OPERATION, msg), ec);
}

static inline bool matches_mask(unsigned char byte, unsigned char mask) {
    unsigned char mask2 = (mask >> 1) | 0x80;
    return (byte & mask2) == mask;
}

static scf_char utf8_char_from_codepoint(scf_codepoint cp) {
    scf_char result = {SCF_UTF8, 0};
    int index = 0;
    
    if (cp <= 0x7F) {
        result.bytes[index++] = cp;
    } else if (cp <= 0x7FF) {
        result.bytes[index++] = 0xC0 + (cp >> 6);
        result.bytes[index++] = 0x80 + (cp & 0x3F);
    } else if (cp <= 0xFFFF) {
        result.bytes[index++] = 0xE0 + (cp >> 12);
        result.bytes[index++] = 0x80 + ((cp >> 6) & 0x3F);
        result.bytes[index++] = 0x80 + (cp & 0x3F);
    } else if (cp <= 0x10FFFF) {
        result.bytes[index++] = 0xF0 + (cp >> 18);
        result.bytes[index++] = 0x80 + ((cp >> 12) & 0x3F);
        result.bytes[index++] = 0x80 + ((cp >> 6) & 0x3F);
        result.bytes[index++] = 0x80 + (cp & 0x3F);
    }
    
    result.byte_count = index;
    return result;
}

static scf_char utf16_char_from_codepoint(scf_codepoint cp, scf_encoding enc) {
    scf_char result = {enc, 2};
    if (enc == SCF_UTF16_BE) {
        result.bytes[0] = cp >> 8;
        result.bytes[1] = cp;
    } else {
        result.bytes[0] = cp;
        result.bytes[2] = cp >> 8;
    }
    
    return result;
}

static scf_codepoint codepoint_from_utf8_char(scf_char ch) {
    scf_codepoint result;
    switch (ch.byte_count) {
        case 1:
            result = ch.bytes[0];
            break;
        case 2:
            result = ch.bytes[0] & 0x1F;
            result <<= 6;
            result += ch.bytes[1] & 0x3F;
            break;
        case 3:
            result = ch.bytes[0] & 0xF;
            result <<= 6;
            result += ch.bytes[1] & 0x3F;
            result <<= 6;
            result += ch.bytes[2] & 0x3F;
            break;
        case 4:
            result = ch.bytes[0] & 0x7;
            result <<= 6;
            result += ch.bytes[1] & 0x3F;
            result <<= 6;
            result += ch.bytes[2] & 0x3F;
            result <<= 6;
            result += ch.bytes[3] & 0x3F;
            break;
        default:
            scf_raise_fatal_error(SCF_INVALID_STRING_OPERATION, "Invalid byte count in utf8 character");
    }
    
    return result;
}

static scf_codepoint codepoint_from_utf16_char(scf_char ch) {
    if (ch.byte_count != 2) {
        scf_raise_fatal_error(SCF_INVALID_STRING_OPERATION, "Invalid byte count in utf16 character");
    }
    
    scf_codepoint bytes[] = {ch.bytes[0], ch.bytes[1]};
    if (ch.encoding == SCF_UTF16_BE) {
        return (bytes[0] << 8) + bytes[1];
    } else {
        return (bytes[1] << 8) + bytes[0];
    }
}

static inline int get_utf8_byte_count(unsigned char first_byte) {
    if (first_byte <= 0x7F) {
        return 1;
    } else if (matches_mask(first_byte, 0xC0)) {
        return 2;
    } else if (matches_mask(first_byte, 0xE0)) {
        return 3;
    } else if (matches_mask(first_byte, 0xF0)) {
        return 4;
    } else {
        return -1;
    }
}

static int validate_and_count_utf8_chars(const void *p, size_t size) {
    const unsigned char *bytes = p;
    size_t index = 0;
    int result = 0;
    for (;;) {
        if (index == size) {
            return result;
        }
        
        int byte_count = get_utf8_byte_count(bytes[index]);
        if (byte_count == -1 || index + byte_count > size) {
            return -1;
        }
        
        scf_char ch = {SCF_UTF8, byte_count};
        
        switch (byte_count) {
            case 4:
                if (!matches_mask(bytes[index + 3], 0x80)) {
                    return -1;
                }
                
                ch.bytes[3] = bytes[index + 3];
            case 3:
                if (!matches_mask(bytes[index + 2], 0x80)) {
                    return -1;
                }
                
                ch.bytes[2] = bytes[index + 2];
            case 2:
                if (!matches_mask(bytes[index + 1], 0x80)) {
                    return -1;
                }
                
                ch.bytes[1] = bytes[index + 1];
            case 1:
                ch.bytes[0] = bytes[index];
                break;
            default:
                return -1;
        }

        scf_codepoint cp = scf_codepoint_from_char(ch);
        if (scf_get_char_info(cp).category == UC_NONE) return -1;
        index += byte_count;
        result++;
    }
}

static int validate_and_count_utf16_chars(const void *p, size_t size, scf_encoding encoding) {
    return (size % 2 == 0 ? (int)(size / 2) : -1);
}

scf_char scf_char_from_codepoint(scf_codepoint cp, scf_encoding enc, scf_err_context *ec) {
    if (cp > scf_last_uc_codepoint()) {
        scf_raise_error(scf_err_info_create(SCF_INVALID_STRING_OPERATION, "Invalid codepoint"), ec);
    }
    
    switch (enc) {
        case SCF_UTF8:
            return utf8_char_from_codepoint(cp);
        case SCF_UTF16_BE:
        case SCF_UTF16_LE:
            return utf16_char_from_codepoint(cp, enc);
        default:
            unsupported_encoding(NULL);
    }
}

scf_codepoint scf_codepoint_from_char(scf_char ch) {
    switch (ch.encoding) {
        case SCF_UTF8:
            return codepoint_from_utf8_char(ch);
        case SCF_UTF16_BE:
        case SCF_UTF16_LE:
            return codepoint_from_utf16_char(ch);
        default:
            unsupported_encoding(NULL);
    }
}

int scf_get_ascii(scf_char ch) {
    scf_codepoint cp = scf_codepoint_from_char(ch);
    if (cp < 0x80) {
        return cp;
    } else {
        return -1;
    }
}

int scf_char_cmp(scf_char ch1, scf_char ch2) {
    scf_codepoint cp1 = scf_codepoint_from_char(ch1);
    scf_codepoint cp2 = scf_codepoint_from_char(ch2);
    return CMP(cp1, cp2);
}

static scf_char_category get_category(scf_char ch) {
    scf_codepoint cp = scf_codepoint_from_char(ch);
    scf_char_info info = scf_get_char_info(cp);
    return info.category;
}

bool scf_is_space(scf_char ch) {
    scf_char_category cat = get_category(ch);
    return (cat & UC_SPACE) != 0;
}

bool scf_is_digit(scf_char ch) {
    scf_char_category cat = get_category(ch);
    return (cat & UC_DIGIT) != 0;
}

bool scf_is_letter(scf_char ch) {
    scf_char_category cat = get_category(ch);
    return (cat & UC_LETTER) != 0;
}



scf_char scf_char_to_lower(scf_char ch) {
    scf_codepoint cp = scf_codepoint_from_char(ch);
    scf_char_info info = scf_get_char_info(cp);
    if (info.category == UC_NONE) {
        return ch;
    } else {
        return scf_char_from_codepoint(info.lc_codepoint, ch.encoding, NULL);
    }
}

int scf_char_to_int(scf_char ch) {
    scf_codepoint cp = scf_codepoint_from_char(ch);
    scf_char_info info = scf_get_char_info(cp);
    if (info.category == UC_NONE) {
        return -1;
    } else {
        return info.digit_value;
    }
}

scf_char scf_char_to_upper(scf_char ch) {
    scf_codepoint cp = scf_codepoint_from_char(ch);
    scf_char_info info = scf_get_char_info(cp);
    if (info.category == UC_NONE) {
        return ch;
    } else {
        return scf_char_from_codepoint(info.uc_codepoint, ch.encoding, NULL);
    }
}

scf_string *scf_string_create(scf_operation *op) {
    scf_string *result = scf_alloc(op, sizeof(scf_string));
    result->char_count = 0;
    result->buf = scf_buffer_create(op, INITIAL_STRING_SIZE);
    return result;
}

void scf_string_append_char(scf_string *s, scf_char c) {
    scf_char converted = scf_convert_char(c, SCF_UTF8);
    scf_buffer_append_bytes(&s->buf, converted.bytes, converted.byte_count);
    
    s->char_count++;
}

int scf_string_cmp(const scf_string *s1, const scf_string *s2) {
    int result;
    size_t s1_byte_count = s1->buf.size;
    size_t s2_byte_count = s2->buf.size;
    size_t number_of_bytes_to_compare = MIN(s1_byte_count, s2_byte_count);
    result = memcmp(s1->buf.data, s2->buf.data, number_of_bytes_to_compare);
    if (result == 0) {
        result = CMP(s1_byte_count, s2_byte_count);
    }
    
    return result;
}

scf_buffer scf_string_to_bytes(const scf_string *s, scf_encoding target_encoding) {
    scf_operation *op = scf_get_operation(s->buf.data);
    scf_buffer result = scf_buffer_create(op, s->char_count);
    if (target_encoding == SCF_UTF8) {
        scf_buffer_append(&result, &s->buf);
    } else {
        scf_string_iterator iter = scf_string_start(s);
        scf_char ch;
        while (scf_string_next(&iter, &ch)) {
            scf_codepoint cp = scf_codepoint_from_char(ch);
            scf_char converted = scf_char_from_codepoint(cp, target_encoding, NULL);
            scf_buffer_append_bytes(&result, converted.bytes, converted.byte_count);
        }
    }
    
    return result;
}

scf_char *scf_string_to_chars(scf_operation *op, const scf_string *s) {
    op = op ? op : scf_get_operation(s);
    scf_char *result = scf_alloc(op, s->char_count * sizeof(scf_char));
    scf_string_iterator iter = scf_string_start(s);
    for (size_t i = 0; i < s->char_count; i++) {
        scf_char ch;
        scf_string_next(&iter, &ch);
        result[i] = ch;
    }
    
    return result;
}


bool scf_string_next(scf_string_iterator *iter, scf_char *c) {
    if (iter->index == iter->s->buf.size) {
        return false;
    }
    
    scf_char result;
    result.encoding = SCF_UTF8;
    int byte_count = get_utf8_byte_count(iter->s->buf.data[iter->index]);
    if (byte_count == -1) {
        decoding_failure(SCF_UTF8, NULL);
    }
    
    if (iter->index + byte_count > iter->s->buf.size) {
        decoding_failure(SCF_UTF8, NULL);
    }
    
    if (c) {
        c->encoding = SCF_UTF8;
        c->byte_count = byte_count;
        memcpy(c->bytes, iter->s->buf.data + iter->index, byte_count);
    }

    iter->index += byte_count;
    return true;
}

bool scf_string_prev(scf_string_iterator *iter, scf_char *c) {
    if (iter->index == 0) {
        return false;
    }
    
    const unsigned char *data = iter->s->buf.data;
    size_t index = iter->index - 1;
    int byte_count = 1;
    while (matches_mask(data[index], 0x80)) {
        if (index == 0 || byte_count == 4) decoding_failure(SCF_UTF8, NULL);
        index--;
        byte_count++;
    }
    
    if (c) {
        c->encoding = SCF_UTF8;
        c->byte_count = byte_count;
        memcpy(c->bytes, iter->s->buf.data + index, byte_count);
    }
    
    iter->index = index;
    return true;
}


void scf_string_append(scf_string *s1, const scf_string *s2) {
    scf_buffer_append(&s1->buf, &s2->buf);
    s1->char_count += s2->char_count;
}

void scf_string_append_cstr(scf_string *s, const char *cstr) {
    SCF_OPERATION(op);
    scf_string_append(s, scf_string_from_cstr(&op, cstr));
    scf_complete(&op);
}

void scf_string_append_ascii(scf_string *s, char ascii) {
    scf_string_append_char(s, scf_ascii(ascii));
}

static scf_string *string_from_utf8(scf_operation *op, const void *p, size_t byte_count, scf_err_context *ec) {
    int char_count = validate_and_count_utf8_chars(p, byte_count);
    if (char_count == -1) {
        decoding_failure(SCF_UTF8, ec);
    }
    
    scf_string *result = scf_alloc(op, sizeof(scf_string));
    result->buf = scf_buffer_create(op, byte_count);
    scf_buffer_append_bytes(&result->buf, p, byte_count);
    result->char_count = char_count;
    return result;
}

static scf_string *string_from_utf16(scf_operation *op, const void *p, size_t byte_count, scf_encoding encoding, scf_err_context *ec) {
    int char_count = validate_and_count_utf16_chars(p, byte_count, encoding);
    if (char_count == -1) {
        decoding_failure(encoding, ec);
    }
    
    const unsigned char *bytes = p;
    scf_string *result = scf_string_create(op);
    for (size_t i = 0; i < byte_count / 2; i++) {
        size_t index = 2 * i;
        scf_char utf16 = {encoding, 2, {bytes[index], bytes[index + 1]}};
        scf_string_append_char(result, utf16);
    }
    
    return result;
}

scf_string *scf_string_from_bytes(scf_operation *op, const void *p, size_t byte_count, scf_encoding encoding, scf_err_context *ec) {
    switch (encoding) {
        case SCF_UTF8:
            return string_from_utf8(op, p, byte_count, ec);
        case SCF_UTF16_BE:
        case SCF_UTF16_LE:
            return string_from_utf16(op, p, byte_count, encoding, ec);
        default:
            unsupported_encoding(NULL);
    }
}


char *scf_string_to_cstr(scf_operation *op, const scf_string *s) {
    op = op ? op : scf_get_operation(s);
    size_t size = s->buf.size;
    char *result = scf_alloc(op, size + 1);
    memcpy(result, s->buf.data, size);
    result[size] = '\0';
    return result;
}

scf_string *scf_string_clone(scf_operation *op, const scf_string *s) {
    op = op ? op : scf_get_operation(s);
    scf_string *result = scf_string_create(op);
    scf_buffer_append(&result->buf, &s->buf);
    result->char_count = s->char_count;
    return result;
}

scf_string_iterator scf_string_iterator_at(const scf_string *s, int index) {
    scf_string_iterator result;
    if (index >= 0) {
        result = scf_string_start(s);
        for (int i = 0; i < index; i++) {
            if (!scf_string_next(&result, NULL)) {
                break;
            }
        }
    } else {
        result = scf_string_end(s);
        for (int i = 0; i < -index; i++) {
            if (!scf_string_prev(&result, NULL)) {
                break;
            }
        }
    }
    
    return result;
}

scf_string *scf_substring(scf_string_iterator start, int char_count) {
    const scf_string *s = start.s;
    scf_operation *op = scf_get_operation(s->buf.data);
    scf_string *result = scf_string_create(op);
    scf_string_iterator iter = start;
    for (int i = 0; i < char_count; i++) {
        scf_char ch;
        if (!scf_string_next(&iter, &ch)) {
            break;
        }
        
        scf_string_append_char(result, ch);
    }
    
    return result;
}

bool scf_string_has_prefix(const scf_string *s, const scf_string *prefix) {
    if (s->char_count >= prefix->char_count) {
        return memcmp(s->buf.data, prefix->buf.data, prefix->buf.size) == 0;
    } else {
        return false;
    }
}

bool scf_string_has_suffix(const scf_string *s, const scf_string *suffix) {
    if (s->char_count >= suffix->char_count) {
        size_t compare_from = s->buf.size - suffix->buf.size;
        return memcmp(s->buf.data + compare_from, suffix->buf.data, suffix->buf.size) == 0;
    } else {
        return false;
    }
}

scf_stringlist *scf_string_split(scf_string *s, scf_char delimiter) {
    scf_operation *op = scf_get_operation(s);
    scf_stringlist *result = scf_stringlist_create(op);
    if (s->char_count) {
        scf_string_iterator iter = scf_string_start(s);
        scf_char ch;
        scf_string *current_string = scf_string_create(op);
        while (scf_string_next(&iter, &ch)) {
            if (scf_char_cmp(ch, delimiter) == 0) {
                scf_stringlist_add(result, current_string);
                current_string = scf_string_create(op);
            } else {
                scf_string_append_char(current_string, ch);
            }
        }
        
        if (current_string->char_count) scf_stringlist_add(result, current_string);
    }
    
    return result;
}

scf_stringlist *scf_stringlist_create(scf_operation *op) {
    scf_stringlist *result = scf_alloc(op, sizeof(scf_stringlist));
    
    result->strings = scf_list_create(op, sizeof(scf_string *), INITIAL_STRINGLIST_SIZE);
    return result;
}

scf_stringlist *scf_stringlist_clone(scf_operation *op, const scf_stringlist *from) {
    op = op ? op : scf_get_operation(from);
    scf_stringlist *result = scf_stringlist_create(op);
    for (size_t i = 0; i < scf_stringlist_size(from); i++) {
        scf_stringlist_add(result, scf_stringlist_get(from, i));
    }
    
    return result;
}

void scf_stringlist_add(scf_stringlist *list, const scf_string *s) {
    scf_string *clone = scf_string_clone(scf_get_operation(list), s);
    scf_list_add(&list->strings, &clone);
}

scf_string *scf_stringlist_get(const scf_stringlist *list, size_t index) {
    scf_string *result;
    scf_list_get(&list->strings, index, &result);
    return result;
}

scf_string *scf_stringlist_get_copy(scf_operation *op, const scf_stringlist *list, size_t index) {
    return scf_string_clone(op, scf_stringlist_get(list, index));
}


void scf_stringlist_clear(scf_stringlist *list) {
    scf_list_clear(&list->strings);
}

void scf_stringlist_insert(scf_stringlist *list, const scf_string *s, size_t before) {
    scf_string *clone = scf_string_clone(scf_get_operation(list), s);
    scf_list_insert(&list->strings, &clone, before);
}

scf_string *scf_stringlist_remove(scf_stringlist *list, size_t index) {
    scf_string *result = scf_stringlist_get(list, index);
    scf_list_remove(&list->strings, index);
    return result;
}

scf_string *scf_stringlist_combine(scf_stringlist *list, scf_string *separator) {
    scf_string *result = scf_string_create(scf_get_operation(list));
    for (size_t i = 0; i < list->strings.size; i++) {
        if (i > 0) scf_string_append(result, separator);
        scf_string *next = scf_stringlist_get(list, i);
        scf_string_append(result, next);
    }
    
    return result;
}


static int default_comparison_func(const void *p1, const void *p2) {
    const scf_string *s1 = SCF_DEREF(const scf_string *, p1);
    const scf_string *s2 = SCF_DEREF(const scf_string *, p2);
    return scf_string_cmp(s1, s2);
}

void scf_stringlist_sort(scf_stringlist *list, scf_comparison_func cmp) {
    if (cmp == NULL) {
        cmp = default_comparison_func;
    }
    
    scf_list_sort(&list->strings, cmp);
}



// extern defs for inline functions
extern scf_string_iterator scf_string_start(const scf_string *s);
extern scf_string_iterator scf_string_end(const scf_string *s);
extern bool scf_is_string_start(scf_string_iterator iter);
extern bool scf_is_string_end(scf_string_iterator iter);
extern scf_string *scf_utf8_string(scf_operation *op);
extern void scf_string_free(scf_string *s);
extern scf_string *scf_string_from_cstr(scf_operation *op, const char *cstr);
extern scf_char scf_ascii(char c);
extern void scf_stringlist_push(scf_stringlist *list, const scf_string *s);
extern scf_string *scf_stringlist_pop(scf_stringlist *list);
extern void scf_stringlist_add_cstr(scf_stringlist *list, const char *cstr);
extern size_t scf_stringlist_size(const scf_stringlist *list);
extern scf_char scf_convert_char(scf_char ch, scf_encoding target_encoding);
extern bool scf_char_equals(scf_char ch1, scf_char ch2);
extern void scf_string_clear(scf_string *s);
extern bool scf_is_null(scf_char ch);
extern bool scf_string_eq(const scf_string *s1, const scf_string *s2);
extern bool scf_char_is_valid(scf_char ch);






