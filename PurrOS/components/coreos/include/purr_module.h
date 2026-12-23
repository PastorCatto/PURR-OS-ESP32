/*
 * purr_module.h - reads a module's payload prefix (Modules/SPEC.md section 5).
 *
 * Plain C with no ESP-IDF dependency, tested on the PC like everything else pure in this
 * codebase. Every field is read byte-safe (memcpy, no struct overlay) since a payload buffer
 * read off flash or LittleFS is never guaranteed to be 4-byte aligned.
 *
 * Two relocation lists, not one (section 4's real lesson): a word whose value will be
 * EXECUTED (the entry point, a function pointer stored in an exported table) must resolve to
 * wherever the module is mapped EXECUTABLE; a word whose value is the address of a global
 * that gets WRITTEN to (or just read) must resolve to the plain WRITABLE copy, since the
 * executable mapping is typically exec+read only, not writable. One combined list can't tell
 * these apart -- purrstrap does, using the compiler's own FUNC/OBJECT symbol types, not which
 * section the linker happened to place something in.
 *
 * Payload layout:
 *   [ entry_offset      : u32 ]                    -- into the code blob below
 *   [ data_reloc_count  : u32 ]
 *   [ data_reloc_offsets: u32 * data_reloc_count ]  -- relocate against the writable base
 *   [ code_reloc_count  : u32 ]
 *   [ code_reloc_offsets: u32 * code_reloc_count ]  -- relocate against the executable base
 *   [ code blob ]                                   -- the base-0 linked flat binary
 */
#ifndef PURR_MODULE_H
#define PURR_MODULE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PURR_MOD_LAYOUT_OK = 0,
    PURR_MOD_LAYOUT_TOO_SHORT,   /* payload too small to even hold the fixed-size fields */
    PURR_MOD_LAYOUT_TOO_MANY,    /* a reloc count is over PURR_RELOC_MAX */
    PURR_MOD_LAYOUT_BAD_SIZE,    /* the prefix (headers + both offset tables) doesn't fit */
    PURR_MOD_LAYOUT_BAD_ENTRY,   /* entry_offset falls outside the code blob */
} purr_module_layout_result_t;

typedef struct {
    uint32_t entry_offset;           /* into the code blob */
    uint32_t data_reloc_count;
    uint32_t data_reloc_table_offset;/* into the payload */
    uint32_t code_reloc_count;
    uint32_t code_reloc_table_offset;/* into the payload */
    uint32_t code_offset;            /* into the payload, where the code blob starts */
    uint32_t code_size;              /* payload_size - code_offset */
} purr_module_layout_t;

/* Reads and validates the prefix. Never trusts a field until it's checked against
 * payload_size, so a hostile or truncated payload is rejected before anything past that is
 * touched. */
purr_module_layout_result_t purr_module_parse_layout(const uint8_t *payload, uint32_t payload_size,
                                                      purr_module_layout_t *out);

/* Copies layout->data_reloc_count offsets out of payload into out_offsets (byte-safe), which
 * must have room for that many uint32_t. Call only after purr_module_parse_layout() OK. */
void purr_module_read_data_relocs(const uint8_t *payload, const purr_module_layout_t *layout,
                                  uint32_t *out_offsets);

/* Same, for layout->code_reloc_count code relocations. */
void purr_module_read_code_relocs(const uint8_t *payload, const purr_module_layout_t *layout,
                                  uint32_t *out_offsets);

const char *purr_module_layout_result_name(purr_module_layout_result_t r);

/* ---- how much memory a loaded module takes
 *
 * The code blob is copied into memory. The module's variables (.bss) are not in the file: the linker put them right after the code, so the loader must make a block big enough
 * for both and zero it, or the module writes over whatever follows it on the heap. purrstrap writes their size as the last 8 bytes of the blob ("PBSS" and the size); those
 * bytes must not be copied, because the variables start where the code ends and the trailer would be the first one's value. A module built before the trailer existed gets an
 * estimate: the highest address it points at (every address it holds is in the data relocation list, as an offset from the module's start) plus room for that last variable. */
#define PURR_MODULE_BSS_MAX         (256u * 1024u)   /* more than this is a damaged or hostile file, not a module */
#define PURR_MODULE_BSS_CUSHION     16u              /* on top of the trailer's size */
#define PURR_MODULE_BSS_OLD_CUSHION 2048u            /* on top of the estimate for a module without a trailer */

typedef struct {
    uint32_t code_size;              /* bytes of the blob to copy (without the trailer) */
    uint32_t bss_size;               /* zeroed bytes that must exist right after them */
    int from_trailer;                /* 1: bss_size came from the trailer, 0: estimated */
} purr_module_mem_t;

/* code/code_size: the code blob as the file holds it. data_offsets/data_count: the data relocation offsets (purr_module_read_data_relocs()). 0, or -1 when the trailer or a
 * pointer claims more than PURR_MODULE_BSS_MAX. */
int purr_module_memory(const uint8_t *code, uint32_t code_size, const uint32_t *data_offsets, uint32_t data_count, purr_module_mem_t *out);

#ifdef __cplusplus
}
#endif

#endif /* PURR_MODULE_H */
