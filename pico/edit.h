/*
 * simimod - the module editor (a tracker): patterns, song order, samples
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_EDIT_H
#define SM_EDIT_H

/* edit the module at path (full path), or a new one when path is NULL
 * (asks for a name; made in the folder shown).  Returns when left. */
void edit_run(const char *path);

/* a one-line text prompt: 1 if Enter, 0 if Esc.  buf holds the start
 * text and gets the result (at most max - 1 bytes, printable ASCII) */
int edit_line(const char *prompt, char *buf, int max);

#endif
