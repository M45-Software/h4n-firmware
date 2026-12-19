/* SPDX-License-Identifier: MIT */
#ifndef VOICE_CONTEXT_H
#define VOICE_CONTEXT_H
#include "entry.h"

/* Only reconsider the speech appended since the last manual edit. Work
 * one field at a time so a change cannot vote for another change. */
static void voice_rescore(VoiceEntry *v, Word start, char choices[][4], const Word *nearby)
{
    Word i=start, previous_numbers=0;
    while (i<v->length) {
        Word begin=i, digits=0, letters=0, number=0, letter=0, at, j;
        char replacement=0;
        while (i<v->length && v->text[i]!='-' && v->text[i]!=' ') {
            if (v->text[i]<='9') {
                ++digits;
                number=i;
            } else {
                ++letters;
                letter=i;
            }
            ++i;
        }
        /* Protect mixed identifiers and leading/trailing indices. A
         * single interior outlier needs six agreeing neighbours. */
        at=digits==1 ? number : letter;
        if ((digits==1 && letters>=6) || (letters==1 && digits>=6)) {
            if (at>=begin+2 && at+2<i) {
                for (j=1; j<nearby[at]; ++j) {
                    char c=choices[at][j];
                    if (digits==1 ? c>='A' : (c>='0' && c<='9')) {
                        replacement=c;
                        break;
                    }
                }
            }
        }
        /* "Oh" in the year of a date with two preceding numeric fields
         * (e.g. 09-12-2O25). Never normalize standalone O or O4. */
        if (previous_numbers>=2 && letters==1 && digits==3 && letter>begin &&
            letter+1<i && v->text[letter]=='O') {
            at=letter;
            replacement='0';
        }
        if (replacement) {
            /* Keep the spoken choice one wheel step away. */
            for (j=1; j<3 && choices[at][j]!=replacement; ++j) {}
            for (; j; --j)
                choices[at][j]=choices[at][j-1];
            choices[at][0]=v->text[at]=replacement;
            v->marked[at]=1;
        }
        previous_numbers=!letters && digits==2 && v->text[i]=='-' ? previous_numbers+1 : 0;
        ++i;
    }
}
#endif
