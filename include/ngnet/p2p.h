/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
#ifndef P2P_H
#define P2P_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the join code's contract is Atyha's (deps/atyha, spec/atyha-v1.md section
   3): eight letters and digits of ABCDEFHJKMNPRTUVWXYZ34579 (none a reader
   could mistake), `XXXX - XXXX` to read out */

/* 1 when the text is a code, its canonical form ("HK4M7TRW") in out
   (size_out >= 9); 0 and "" in out when it is not one. Takes it pasted alone
   or as "XXXX-XXXX", "xxxx xxxx", "ngspades://XXXX-XXXX/" (the scheme in any
   case): white space around it is trimmed, '-', ' ', '\t' and '/' dropped */
int p2p_code_norm(const char* pasted, char* out, size_t size_out);
/* any text that begins a code: the server list's address box may take
   the friend's message's code as it is */
int p2p_code_loose(const char* pasted, char* out, size_t size_out);
/* as a friend reads it out over the phone: `XXXX - XXXX` (size_out >= 12) */
void p2p_code_display(const char* code, char* out, size_t size_out);
/* a fresh code for this match, handed to the started server
   (--join-code) */
const char* p2p_code_generate(void);

#ifdef __cplusplus
}
#endif

#endif
