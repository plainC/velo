/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "lib.h"

/** The second file's own helper,
 *  which the first file's does not see. */
static int
helper(int a_rather_long_parameter_name, int another_rather_long_parameter_name,
       int value)
{
    return a_rather_long_parameter_name + another_rather_long_parameter_name +
           value * 2;
}

int
shared_step(int value)
{
    return helper(0, 0, value);
}

FILE *
pair_stream(void)
{
    return stdout;
}

int local_only(int value);

int
local_only(int value)
{
    return value + 1;
}

/** Longer than a slice prints. */
int
big_dispatch(int code)
{
    switch (code) {
    case 1:
        return shared_step(1);
    case 2:
        return shared_step(2);
    case 3:
        return shared_step(3);
    case 4:
        return shared_step(4);
    case 5:
        return shared_step(5);
    case 6:
        return shared_step(6);
    case 7:
        return shared_step(7);
    case 8:
        return shared_step(8);
    case 9:
        return shared_step(9);
    case 10:
        return shared_step(10);
    case 11:
        return shared_step(11);
    case 12:
        return shared_step(12);
    case 13:
        return shared_step(13);
    case 14:
        return shared_step(14);
    case 15:
        return shared_step(15);
    case 16:
        return shared_step(16);
    case 17:
        return shared_step(17);
    case 18:
        return shared_step(18);
    case 19:
        return shared_step(19);
    case 20:
        return shared_step(20);
    case 21:
        return shared_step(21);
    case 22:
        return shared_step(22);
    case 23:
        return shared_step(23);
    case 24:
        return shared_step(24);
    case 25:
        return shared_step(25);
    case 26:
        return shared_step(26);
    case 27:
        return shared_step(27);
    case 28:
        return shared_step(28);
    case 29:
        return shared_step(29);
    case 30:
        return shared_step(30);
    case 31:
        return shared_step(31);
    case 32:
        return shared_step(32);
    case 33:
        return shared_step(33);
    case 34:
        return shared_step(34);
    case 35:
        return shared_step(35);
    case 36:
        return shared_step(36);
    case 37:
        return shared_step(37);
    case 38:
        return shared_step(38);
    case 39:
        return shared_step(39);
    case 40:
        return shared_step(40);
    case 41:
        return shared_step(41);
    case 42:
        return shared_step(42);
    case 43:
        return shared_step(43);
    case 44:
        return shared_step(44);
    case 45:
        return shared_step(45);
    case 46:
        return shared_step(46);
    case 47:
        return shared_step(47);
    case 48:
        return shared_step(48);
    case 49:
        return shared_step(49);
    case 50:
        return shared_step(50);
    case 51:
        return shared_step(51);
    case 52:
        return shared_step(52);
    case 53:
        return shared_step(53);
    case 54:
        return shared_step(54);
    case 55:
        return shared_step(55);
    case 56:
        return shared_step(56);
    case 57:
        return shared_step(57);
    case 58:
        return shared_step(58);
    case 59:
        return shared_step(59);
    case 60:
        return shared_step(60);
    case 61:
        return shared_step(61);
    case 62:
        return shared_step(62);
    case 63:
        return shared_step(63);
    case 64:
        return shared_step(64);
    case 65:
        return shared_step(65);
    case 66:
        return shared_step(66);
    case 67:
        return shared_step(67);
    case 68:
        return shared_step(68);
    case 69:
        return shared_step(69);
    case 70:
        return shared_step(70);
    case 71:
        return shared_step(71);
    case 72:
        return shared_step(72);
    case 73:
        return shared_step(73);
    case 74:
        return shared_step(74);
    case 75:
        return shared_step(75);
    case 76:
        return shared_step(76);
    case 77:
        return shared_step(77);
    case 78:
        return shared_step(78);
    case 79:
        return shared_step(79);
    case 80:
        return shared_step(80);
    case 81:
        return shared_step(81);
    case 82:
        return shared_step(82);
    case 83:
        return shared_step(83);
    case 84:
        return shared_step(84);
    case 85:
        return shared_step(85);
    case 86:
        return shared_step(86);
    case 87:
        return shared_step(87);
    case 88:
        return shared_step(88);
    case 89:
        return shared_step(89);
    case 90:
        return shared_step(90);
    case 91:
        return shared_step(91);
    case 92:
        return shared_step(92);
    case 93:
        return shared_step(93);
    case 94:
        return shared_step(94);
    case 95:
        return shared_step(95);
    case 96:
        return shared_step(96);
    case 97:
        return shared_step(97);
    case 98:
        return shared_step(98);
    case 99:
        return shared_step(99);
    case 100:
        return shared_step(100);
    case 101:
        return shared_step(101);
    case 102:
        return shared_step(102);
    case 103:
        return shared_step(103);
    case 104:
        return shared_step(104);
    case 105:
        return shared_step(105);
    case 106:
        return shared_step(106);
    case 107:
        return shared_step(107);
    case 108:
        return shared_step(108);
    case 109:
        return shared_step(109);
    case 110:
        return shared_step(110);
    case 111:
        return shared_step(111);
    case 112:
        return shared_step(112);
    case 113:
        return shared_step(113);
    case 114:
        return shared_step(114);
    case 115:
        return shared_step(115);
    case 116:
        return shared_step(116);
    case 117:
        return shared_step(117);
    case 118:
        return shared_step(118);
    case 119:
        return shared_step(119);
    case 120:
        return shared_step(120);
    case 121:
        return shared_step(121);
    case 122:
        return shared_step(122);
    case 123:
        return shared_step(123);
    case 124:
        return shared_step(124);
    case 125:
        return shared_step(125);
    case 126:
        return shared_step(126);
    case 127:
        return shared_step(127);
    case 128:
        return shared_step(128);
    case 129:
        return shared_step(129);
    case 130:
        return shared_step(130);
    case 131:
        return shared_step(131);
    case 132:
        return shared_step(132);
    case 133:
        return shared_step(133);
    case 134:
        return shared_step(134);
    case 135:
        return shared_step(135);
    case 136:
        return shared_step(136);
    case 137:
        return shared_step(137);
    case 138:
        return shared_step(138);
    case 139:
        return shared_step(139);
    case 140:
        return shared_step(140);
    case 141:
        return shared_step(141);
    case 142:
        return shared_step(142);
    case 143:
        return shared_step(143);
    case 144:
        return shared_step(144);
    case 145:
        return shared_step(145);
    case 146:
        return shared_step(146);
    case 147:
        return shared_step(147);
    case 148:
        return shared_step(148);
    case 149:
        return shared_step(149);
    case 150:
        return shared_step(150);
    case 151:
        return shared_step(151);
    case 152:
        return shared_step(152);
    case 153:
        return shared_step(153);
    case 154:
        return shared_step(154);
    case 155:
        return shared_step(155);
    case 156:
        return shared_step(156);
    case 157:
        return shared_step(157);
    case 158:
        return shared_step(158);
    case 159:
        return shared_step(159);
    default:
        return 0;
    }
}
