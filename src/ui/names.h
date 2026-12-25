#ifndef VITATUBE_NAMES_H
#define VITATUBE_NAMES_H

/* Alphabetical order of names: digits first, then Latin letters without regard
 * to case and accents, then other scripts. Below, equal or above 0. */
int names_compare(const char *a, const char *b);

/* The letter a name is listed under, in capitals; "#" for digits and names
 * without any letter. */
void names_letter(const char *name, char out[5]);

#endif
