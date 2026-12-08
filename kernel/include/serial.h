/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_SERIAL_H
#define TURRPO_SERIAL_H
void serial_init(void);
void serial_write_char(char c);
void serial_write(const char *s);
#endif
