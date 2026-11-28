/* Readable text form of su25.cfg, the pilot roster (port addition; layout in
 * docs/formats/cfg.md). The binary file stays the real one (byte-compatible with the original);
 * the text is ini-like and round-trips losslessly: every byte of the 0xeb-byte file is in it,
 * including the bytes the original leaves behind a shorter name. */
#ifndef SU_SAVETEXT_H
#define SU_SAVETEXT_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "career.h"

void save_text_write(const uint8_t bin[CFG_SIZE], FILE *out);
/* false (and a message in err) on a malformed file; fields that are missing are 0 */
bool save_text_read(const char *text, uint8_t bin[CFG_SIZE], char *err, size_t errn);

/* hook config_save: write su25.cfg.txt after each save when [save] text_copy = true */
void save_text_install(void);

/* command line: --export-save / --import-save ("-" = stdout/stdin). 0 on success. */
int save_export(const char *cfg_path, const char *txt_path);
int save_import(const char *txt_path, const char *cfg_path);

#endif
