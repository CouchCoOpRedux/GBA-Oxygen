/* Oxygen - cheat files (cht.c) */
#ifndef CHT_H
#define CHT_H
int  cht_open(int g);                 /* -1 no cheat file; else the number of cheats */
void cht_close(void);                 /* saves the picks */
const char *cht_path(void);
int  cht_n(void);
int  cht_nopts(int i);                /* 1: a plain cheat (on / off) */
void cht_name(int i, char *out, int max);
int  cht_value(int i, char *out, int max);   /* 0 off, 1 on, 2 a value (its name in out) */
int  cht_on_count(void);
void cht_off(int i);
int  cht_toggle(int i);
int  cht_load_opts(int i);
void cht_opt_name(int k, char *out, int max);
int  cht_opt_chosen(int i);
void cht_choose(int i, int k);
int  cht_build(int g, u8 *rd512, u8 *out, u32 max, int *count);
#endif
