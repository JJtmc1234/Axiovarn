/* SPDX-License-Identifier: GPL-3.0-only */
/* US QWERTY keymap. Add layouts by defining another struct ax_keymap. */
#include <ax/kbd.h>

#define K(n) [AX_KEY_##n]

static const uint8_t us_normal[AX_KEY_COUNT] = {
	K(1)='1', K(2)='2', K(3)='3', K(4)='4', K(5)='5', K(6)='6', K(7)='7',
	K(8)='8', K(9)='9', K(0)='0', K(MINUS)='-', K(EQUAL)='=',
	K(Q)='q', K(W)='w', K(E)='e', K(R)='r', K(T)='t', K(Y)='y', K(U)='u',
	K(I)='i', K(O)='o', K(P)='p', K(LBRACKET)='[', K(RBRACKET)=']',
	K(A)='a', K(S)='s', K(D)='d', K(F)='f', K(G)='g', K(H)='h', K(J)='j',
	K(K)='k', K(L)='l', K(SEMICOLON)=';', K(APOSTROPHE)='\'', K(GRAVE)='`',
	K(BACKSLASH)='\\', K(Z)='z', K(X)='x', K(C)='c', K(V)='v', K(B)='b',
	K(N)='n', K(M)='m', K(COMMA)=',', K(DOT)='.', K(SLASH)='/',
	K(SPACE)=' ', K(ISO)='\\',
};

static const uint8_t us_shifted[AX_KEY_COUNT] = {
	K(1)='!', K(2)='@', K(3)='#', K(4)='$', K(5)='%', K(6)='^', K(7)='&',
	K(8)='*', K(9)='(', K(0)=')', K(MINUS)='_', K(EQUAL)='+',
	K(Q)='Q', K(W)='W', K(E)='E', K(R)='R', K(T)='T', K(Y)='Y', K(U)='U',
	K(I)='I', K(O)='O', K(P)='P', K(LBRACKET)='{', K(RBRACKET)='}',
	K(A)='A', K(S)='S', K(D)='D', K(F)='F', K(G)='G', K(H)='H', K(J)='J',
	K(K)='K', K(L)='L', K(SEMICOLON)=':', K(APOSTROPHE)='"', K(GRAVE)='~',
	K(BACKSLASH)='|', K(Z)='Z', K(X)='X', K(C)='C', K(V)='V', K(B)='B',
	K(N)='N', K(M)='M', K(COMMA)='<', K(DOT)='>', K(SLASH)='?',
	K(SPACE)=' ', K(ISO)='|',
};

const struct ax_keymap ax_keymap_us = {
	.name = "us", .normal = us_normal, .shifted = us_shifted, .altgr = 0,
};
