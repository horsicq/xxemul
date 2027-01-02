/* SPDX-License-Identifier: MIT */

/* Categories, numbers and letter case, as in .NET Framework. */

#include "xxemul_dotnet_unicode_data.inc"

typedef enum dotnet_letters { LETTERS_INVARIANT, LETTERS_CULTURE, LETTERS_TURKIC } dotnet_letters;

/* CharUnicodeInfo.GetUnicodeCategory. */
static unsigned unicode_category(uint32_t ch)
{
    size_t left = 0, right = sizeof(dotnet_categories) / sizeof(*dotnet_categories);
    while (right - left > 1) {
        size_t middle = (left + right) / 2;
        if (dotnet_categories[middle].first <= ch) left = middle;
        else right = middle;
    }
    return dotnet_categories[left].category;
}

/* The methods of Char have an older table for Latin-1. */
static unsigned unicode_char_category(uint32_t ch)
{
    return ch == 0xaa || ch == 0xba ? 1u : ch == 0xad ? 19u : ch == 0xa7 || ch == 0xb6 ? 28u : unicode_category(ch);
}

/* 0: another number, 1: digit, 2: decimal digit, -1: no number. */
static int unicode_number(uint32_t ch, double *number)
{
    size_t left = 0, right = sizeof(dotnet_numbers) / sizeof(*dotnet_numbers);
    *number = -1;
    while (left < right) {
        size_t middle = (left + right) / 2;
        if (dotnet_numbers[middle].last < ch) left = middle + 1;
        else right = middle;
    }
    if (left == sizeof(dotnet_numbers) / sizeof(*dotnet_numbers) || ch < dotnet_numbers[left].first) return -1;
    *number = dotnet_numbers[left].value + (ch - dotnet_numbers[left].first);
    return dotnet_numbers[left].kind;
}

static int unicode_mapped(const unicode_run *runs, size_t count, uint16_t *ch)
{
    size_t left = 0, right = count;
    while (left < right) {
        size_t middle = (left + right) / 2;
        if (runs[middle].last < *ch) left = middle + 1;
        else right = middle;
    }
    if (left == count || *ch < runs[left].first) return 0;
    *ch = (uint16_t)((int32_t)*ch + runs[left].delta);
    return 1;
}

#define UNICODE_MAP(table, ch) unicode_mapped(table, sizeof(table) / sizeof(*(table)), ch)

static uint16_t unicode_upper(uint16_t ch, dotnet_letters letters)
{
    if (letters == LETTERS_TURKIC && ch == 'i') return 0x130;
    if (ch < 128) return ch >= 'a' && ch <= 'z' ? (uint16_t)(ch - 32) : ch;
    if (letters == LETTERS_INVARIANT || !UNICODE_MAP(dotnet_culture_upper, &ch)) UNICODE_MAP(dotnet_upper, &ch);
    return ch;
}

static uint16_t unicode_lower(uint16_t ch, dotnet_letters letters)
{
    if (letters == LETTERS_TURKIC && ch == 'I') return 0x131;
    if (ch < 128) return ch >= 'A' && ch <= 'Z' ? (uint16_t)(ch + 32) : ch;
    if (letters == LETTERS_INVARIANT || !UNICODE_MAP(dotnet_culture_lower, &ch)) UNICODE_MAP(dotnet_lower, &ch);
    return ch;
}

/* The letters of a culture, or of the current one. */
static dotnet_letters unicode_letters(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t culture)
{
    static const char prefix[] = "System.Globalization.CultureInfo:";
    const bcl_object *o = culture ? lookup(h, vm, culture) : h->current_culture ? lookup(h, h->culture_vm, h->current_culture) : NULL;
    const char *name = o ? o->kind == BCL_CONSTANT && o->name && !strncmp(o->name, prefix, sizeof(prefix) - 1) ? o->name + sizeof(prefix) - 1 : "" :
                       number_user_culture(h);
    if (!*name || (o && number_of(h, o) == &number_invariant)) return LETTERS_INVARIANT;
    return ((name[0] | 32) == 't' && (name[1] | 32) == 'r') || ((name[0] | 32) == 'a' && (name[1] | 32) == 'z') ? LETTERS_TURKIC : LETTERS_CULTURE;
}
