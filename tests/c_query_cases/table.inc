/* SPDX-License-Identifier: GPL-2.0-only */
/* Included once by a.c. */

int
table_run(int value)
{
    int sum = 0;
    for (unsigned i = 0; i < sizeof(g_table) / sizeof(g_table[0]); i++) {
        sum += g_table[i](value);
    }
    return sum;
}
