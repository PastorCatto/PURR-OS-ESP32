#include "purr_module.h"

#include <string.h>

#include "purr_relocate.h"

#define FIXED_HEADER_SIZE 8u  /* entry_offset (4) + data_reloc_count (4) */

purr_module_layout_result_t purr_module_parse_layout(const uint8_t *payload, uint32_t payload_size,
                                                      purr_module_layout_t *out)
{
    if (payload_size < FIXED_HEADER_SIZE) {
        return PURR_MOD_LAYOUT_TOO_SHORT;
    }

    uint32_t entry_offset, data_reloc_count;
    memcpy(&entry_offset, payload + 0, 4);
    memcpy(&data_reloc_count, payload + 4, 4);
    if (data_reloc_count > PURR_RELOC_MAX) {
        return PURR_MOD_LAYOUT_TOO_MANY;
    }

    uint32_t data_reloc_table_offset = FIXED_HEADER_SIZE;
    uint64_t after_data64 = (uint64_t)data_reloc_table_offset + (uint64_t)data_reloc_count * 4u;
    /* Need 4 more bytes here for code_reloc_count itself. */
    if (after_data64 + 4u > payload_size) {
        return PURR_MOD_LAYOUT_BAD_SIZE;
    }
    uint32_t code_reloc_count_offset = (uint32_t)after_data64;

    uint32_t code_reloc_count;
    memcpy(&code_reloc_count, payload + code_reloc_count_offset, 4);
    if (code_reloc_count > PURR_RELOC_MAX) {
        return PURR_MOD_LAYOUT_TOO_MANY;
    }

    uint32_t code_reloc_table_offset = code_reloc_count_offset + 4u;
    uint64_t code_offset64 = (uint64_t)code_reloc_table_offset + (uint64_t)code_reloc_count * 4u;
    if (code_offset64 > payload_size) {
        return PURR_MOD_LAYOUT_BAD_SIZE;
    }
    uint32_t code_offset = (uint32_t)code_offset64;
    uint32_t code_size = payload_size - code_offset;

    if (entry_offset >= code_size) {
        return PURR_MOD_LAYOUT_BAD_ENTRY;
    }

    out->entry_offset = entry_offset;
    out->data_reloc_count = data_reloc_count;
    out->data_reloc_table_offset = data_reloc_table_offset;
    out->code_reloc_count = code_reloc_count;
    out->code_reloc_table_offset = code_reloc_table_offset;
    out->code_offset = code_offset;
    out->code_size = code_size;
    return PURR_MOD_LAYOUT_OK;
}

void purr_module_read_data_relocs(const uint8_t *payload, const purr_module_layout_t *layout,
                                  uint32_t *out_offsets)
{
    for (uint32_t i = 0; i < layout->data_reloc_count; i++) {
        memcpy(&out_offsets[i], payload + layout->data_reloc_table_offset + i * 4u, 4);
    }
}

void purr_module_read_code_relocs(const uint8_t *payload, const purr_module_layout_t *layout,
                                  uint32_t *out_offsets)
{
    for (uint32_t i = 0; i < layout->code_reloc_count; i++) {
        memcpy(&out_offsets[i], payload + layout->code_reloc_table_offset + i * 4u, 4);
    }
}

int purr_module_memory(const uint8_t *code, uint32_t code_size, const uint32_t *data_offsets, uint32_t data_count, purr_module_mem_t *out)
{
    out->code_size = code_size;
    out->bss_size = 0;
    out->from_trailer = 0;

    if (code_size >= 8 && memcmp(code + code_size - 8, "PBSS", 4) == 0) {
        uint32_t bss;
        memcpy(&bss, code + code_size - 4, 4);
        if (bss > PURR_MODULE_BSS_MAX) {
            return -1;
        }
        out->code_size = code_size - 8;
        out->bss_size = bss + PURR_MODULE_BSS_CUSHION;
        out->from_trailer = 1;
        return 0;
    }

    /* no trailer: the highest address the module points at, past its own end */
    uint32_t top = 0;
    int points_past = 0;
    for (uint32_t i = 0; i < data_count; i++) {
        uint32_t off = data_offsets[i];
        if (off > code_size || code_size - off < 4u) {
            continue;                                   /* the relocation step refuses it later */
        }
        uint32_t v;
        memcpy(&v, code + off, 4);
        if (v >= code_size) {
            if (v - code_size > PURR_MODULE_BSS_MAX) {
                return -1;
            }
            points_past = 1;
            if (v - code_size > top) {
                top = v - code_size;
            }
        }
    }
    if (points_past) {
        out->bss_size = top + PURR_MODULE_BSS_OLD_CUSHION;
    }
    return 0;
}

const char *purr_module_layout_result_name(purr_module_layout_result_t r)
{
    switch (r) {
    case PURR_MOD_LAYOUT_OK:        return "ok";
    case PURR_MOD_LAYOUT_TOO_SHORT: return "too-short";
    case PURR_MOD_LAYOUT_TOO_MANY:  return "too-many-relocs";
    case PURR_MOD_LAYOUT_BAD_SIZE:  return "bad-size";
    case PURR_MOD_LAYOUT_BAD_ENTRY: return "bad-entry";
    default:                        return "unknown";
    }
}
