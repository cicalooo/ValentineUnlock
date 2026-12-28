/* How each weapon's triggers feel, from OldKrab's rdr2-dualsense
 * (https://github.com/OldKrab/rdr2-dualsense, tools/trigger_lab/data/weapons.json):
 *
 * MIT License
 *
 * Copyright (c) 2026 OldKrab
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
#pragma once
#include <stdint.h>

enum { GUN, AUTO, BOW, THROW, ROPE };
/* strengths are 0 (free) to 8, for each tenth of the way down */
static const struct gun {
    uint32_t hash;           /* of WEAPON_<name> */
    uint8_t kind;
    uint8_t dead;            /* empty, there is nothing to pull against */
    uint8_t aim[10];         /* L2 */
    uint8_t pull[10];        /* R2 up to the shot */
    uint8_t work[10];        /* R2 to cock it or work its action first */
    uint8_t kick[7];         /* the shot in R2, step by step */
    uint8_t kick_ms, kick_hz; /* a step's length; how fast it shakes */
    uint8_t slack, tense;    /* bow and ropes: R2 at first, and fully drawn */
} GUNS[] = {
    /* REVOLVER_CATTLEMAN */
    {0x169f59f7, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 6, 7, 0, 0, 0, 0, 0}, {0, 2, 3, 4, 5, 6, 7, 0, 0, 0}, {8, 7, 4, 2, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_CATTLEMAN_MEXICAN */
    {0x16d655f7, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 5, 6, 0, 0, 0, 0, 0}, {0, 2, 3, 4, 5, 6, 7, 0, 0, 0}, {8, 7, 4, 2, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_SCHOFIELD */
    {0x7bbd1ff6, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 6, 8, 0, 0, 0, 0, 0}, {0, 2, 3, 4, 5, 6, 7, 0, 0, 0}, {8, 7, 4, 2, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_SCHOFIELD_CALLOWAY */
    {0x0247e783, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 5, 7, 0, 0, 0, 0, 0}, {0, 2, 3, 4, 5, 6, 7, 0, 0, 0}, {8, 7, 4, 2, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_SCHOFIELD_GOLDEN */
    {0xe195d259, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 5, 7, 0, 0, 0, 0, 0}, {0, 2, 3, 4, 5, 6, 7, 0, 0, 0}, {8, 7, 4, 2, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_LEMAT */
    {0x5b2d26b5, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 7, 8, 0, 0, 0, 0, 0}, {0, 3, 4, 5, 6, 7, 8, 0, 0, 0}, {8, 8, 5, 2, 0, 0, 0}, 16, 36, 0, 0},
    /* REVOLVER_NAVY */
    {0x07e945c8, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 5, 6, 0, 0, 0, 0, 0}, {0, 2, 3, 4, 5, 6, 7, 0, 0, 0}, {7, 5, 2, 1, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_DOUBLEACTION */
    {0x0797fbf5, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 2, 3, 4, 6, 7, 8, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 6, 3, 1, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_DOUBLEACTION_MICAH */
    {0x02300c65, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 2, 3, 3, 4, 5, 6, 8, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 6, 3, 1, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_DOUBLEACTION_GAMBLER */
    {0x83dd5617, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 2, 3, 4, 5, 6, 7, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 6, 3, 1, 0, 0, 0}, 16, 40, 0, 0},
    /* REVOLVER_DOUBLEACTION_EXOTIC */
    {0x23c706cd, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 2, 3, 4, 5, 6, 7, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 6, 3, 1, 0, 0, 0}, 16, 40, 0, 0},
    /* PISTOL_VOLCANIC */
    {0x020d13ff, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 1, 3, 6, 0, 0, 0, 0, 0}, {0, 1, 2, 3, 3, 3, 4, 0, 0, 0}, {5, 3, 1, 0, 0, 0, 0}, 12, 70, 0, 0},
    /* PISTOL_SEMIAUTO */
    {0x657065d6, GUN, 1, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 1, 2, 4, 6, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {7, 4, 1, 0, 0, 0, 0}, 12, 60, 0, 0},
    /* PISTOL_MAUSER */
    {0x8580c63e, GUN, 1, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 2, 2, 3, 4, 6, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {7, 4, 1, 0, 0, 0, 0}, 12, 60, 0, 0},
    /* PISTOL_M1899 */
    {0x5b78b8dd, GUN, 1, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 1, 3, 5, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {7, 4, 1, 0, 0, 0, 0}, 12, 60, 0, 0},
    /* REPEATER_CARBINE */
    {0xf5175ba1, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 2, 6, 7, 0, 0, 0, 0}, {0, 2, 4, 5, 5, 5, 6, 0, 0, 0}, {8, 6, 4, 2, 1, 0, 0}, 18, 36, 0, 0},
    /* REPEATER_WINCHESTER */
    {0xa84762ec, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 2, 6, 7, 0, 0, 0, 0}, {0, 2, 4, 5, 5, 5, 6, 0, 0, 0}, {8, 7, 5, 2, 1, 0, 0}, 18, 36, 0, 0},
    /* REPEATER_HENRY */
    {0x95b24592, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 3, 7, 8, 0, 0, 0, 0}, {0, 2, 4, 5, 5, 5, 6, 0, 0, 0}, {8, 8, 5, 2, 1, 0, 0}, 18, 36, 0, 0},
    /* REPEATER_EVANS */
    {0x7194721e, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 2, 6, 7, 0, 0, 0, 0}, {0, 3, 5, 6, 7, 5, 6, 0, 0, 0}, {8, 6, 4, 2, 1, 0, 0}, 18, 36, 0, 0},
    /* RIFLE_VARMINT */
    {0xddf7bc1e, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 1, 1, 3, 6, 0, 0, 0, 0, 0}, {0, 1, 2, 2, 2, 2, 3, 0, 0, 0}, {3, 1, 0, 0, 0, 0, 0}, 10, 80, 0, 0},
    /* RIFLE_SPRINGFIELD */
    {0x63f46de6, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 0, 1, 2, 6, 0, 0, 0, 0, 0}, {0, 3, 4, 5, 6, 7, 0, 0, 0, 0}, {8, 8, 6, 3, 1, 0, 0}, 22, 28, 0, 0},
    /* RIFLE_BOLTACTION */
    {0x772c8dd6, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 1, 2, 6, 8, 0, 0, 0}, {0, 6, 5, 1, 1, 2, 4, 6, 0, 0}, {8, 8, 5, 3, 1, 0, 0}, 20, 30, 0, 0},
    /* RIFLE_ELEPHANT */
    {0x99a23408, GUN, 0, {1, 1, 1, 2, 3, 3, 3, 3, 3, 3}, {0, 0, 1, 2, 6, 8, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 8, 8, 6, 3, 1, 0}, 24, 22, 0, 0},
    /* SNIPERRIFLE_ROLLINGBLOCK */
    {0xe1d2b317, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 0, 0, 1, 4, 0, 0, 0, 0, 0}, {0, 3, 4, 5, 6, 7, 0, 0, 0, 0}, {8, 8, 6, 3, 1, 0, 0}, 22, 28, 0, 0},
    /* SNIPERRIFLE_ROLLINGBLOCK_EXOTIC */
    {0x4e328256, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 0, 0, 1, 3, 0, 0, 0, 0, 0}, {0, 3, 4, 5, 6, 7, 0, 0, 0, 0}, {8, 8, 6, 3, 1, 0, 0}, 22, 28, 0, 0},
    /* SNIPERRIFLE_CARCANO */
    {0x53944780, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 1, 2, 6, 8, 0, 0, 0}, {0, 6, 5, 1, 1, 2, 4, 6, 0, 0}, {8, 8, 5, 3, 1, 0, 0}, 20, 30, 0, 0},
    /* SHOTGUN_DOUBLEBARREL */
    {0x6dfa071b, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 0, 1, 2, 6, 8, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 8, 8, 5, 2, 0, 0}, 22, 25, 0, 0},
    /* SHOTGUN_DOUBLEBARREL_EXOTIC */
    {0x2250e150, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 0, 1, 2, 6, 8, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 8, 8, 5, 2, 0, 0}, 22, 25, 0, 0},
    /* SHOTGUN_SAWEDOFF */
    {0x1765a8f8, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 0, 1, 2, 6, 8, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 8, 7, 4, 1, 0, 0}, 18, 28, 0, 0},
    /* SHOTGUN_PUMP */
    {0x31b7b9fe, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 2, 6, 8, 0, 0, 0, 0}, {0, 3, 4, 4, 4, 4, 5, 0, 0, 0}, {8, 8, 7, 4, 2, 0, 0}, 22, 25, 0, 0},
    /* SHOTGUN_REPEATING */
    {0x63ca782a, GUN, 0, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 1, 2, 6, 8, 0, 0, 0, 0}, {0, 3, 5, 6, 6, 6, 7, 0, 0, 0}, {8, 8, 7, 4, 2, 0, 0}, 22, 25, 0, 0},
    /* SHOTGUN_SEMIAUTO */
    {0x6d9bb970, GUN, 1, {1, 1, 1, 2, 2, 2, 2, 2, 2, 2}, {0, 1, 2, 4, 7, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 7, 5, 2, 0, 0, 0}, 20, 28, 0, 0},
    /* BOW */
    {0x88a8505c, BOW, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {6, 3, 1, 0, 0, 0, 0}, 14, 130, 3, 8},
    /* BOW_IMPROVED */
    {0x06e0f12b, BOW, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {6, 3, 1, 0, 0, 0, 0}, 14, 130, 4, 8},
    /* THROWN_THROWING_KNIVES */
    {0xd2718d48, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 2, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_THROWING_KNIVES_IMPROVED */
    {0x5f4bd661, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 2, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_THROWING_KNIVES_POISON */
    {0x53f7666f, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 2, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_TOMAHAWK */
    {0xa5e972d7, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 4, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_TOMAHAWK_ANCIENT */
    {0x7f23b6c7, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 4, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_TOMAHAWK_IMPROVED */
    {0xe0ce459c, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 4, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_DYNAMITE */
    {0xa64daa5e, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 3, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_DYNAMITE_VOLATILE */
    {0xde1196f6, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 3, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_MOLOTOV */
    {0x7067e7a7, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 3, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_MOLOTOV_VOLATILE */
    {0xb274389e, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 3, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_BOLAS */
    {0x44a09550, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 2, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* THROWN_POISONBOTTLE */
    {0xdd8e0d05, THROW, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 3, 3, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 0, 0},
    /* LASSO */
    {0x7a8a724a, ROPE, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 1, 2, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 3, 7},
    /* LASSO_REINFORCED */
    {0xd7736a50, ROPE, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 1, 2, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 4, 8},
    /* FISHINGROD */
    {0xaba87754, ROPE, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 1, 1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 2, 7},
    /* PISTOL_FLAREGUN */
    {0x8baa77b4, GUN, 0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 1, 3, 4, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {5, 3, 1, 0, 0, 0, 0}, 16, 45, 0, 0},
    /* TURRET_GATLING */
    {0xda8580ed, AUTO, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 1, 2, 3, 3, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {6, 0, 0, 0, 0, 0, 0}, 20, 7, 0, 0},
    /* TURRET_MAXIM */
    {0xb8da7676, AUTO, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 1, 2, 3, 3, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {6, 0, 0, 0, 0, 0, 0}, 20, 9, 0, 0},
    /* TURRET_CANNON */
    {0x5fe99c93, GUN, 0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 1, 2, 4, 6, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {8, 8, 8, 7, 5, 3, 1}, 30, 18, 0, 0},
};
#define GUN_COUNT (sizeof(GUNS) / sizeof(GUNS[0]))
