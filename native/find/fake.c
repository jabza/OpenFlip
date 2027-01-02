// Answers that are always the same, for the PC build, the simulator and the
// tests. Each comes at the second look, so that the screen in between shows.
#include "fake.h"
#include "find.h"
#include <string.h>

static char asked;
static int looks;
static bool broken;

static const char places[] =
    "51.508039\t-0.128069\tTrafalgar Square\tLondon WC2N 5DN\n"
    "51.508929\t-0.128299\tNational Gallery\tTrafalgar Square, London WC2N 5DN\n"
    "51.508768\t-0.126745\tSt Martin-in-the-Fields\tTrafalgar Square, London WC2N 4JJ\n"
    "51.507351\t-0.127758\tCharing Cross\tLondon SW1A 2DX\n";
static const char near[] =
    "51.509100\t-0.126900\tCafé in the Crypt\tTrafalgar Square, London WC2N 4JJ\n"
    "51.509870\t-0.126420\tNotes\t31 St Martin's Lane, London WC2N 4ER\n"
    "51.510610\t-0.130490\tBar Italia\t22 Frith Street, London W1D 4RF\n";
static const char street[] = "51.508000\t-0.127600\t2 Northumberland Avenue\tLondon WC2N 5BY\n";
static const char articles[] =
    "Lighthouse\tStructure designed to emit light to aid navigation\n"
    "Lighthouse of Alexandria\tAncient lighthouse in Egypt\n"
    "Lighthouse keeper\tPerson who tends a lighthouse\n";

void fake_find(bool works) { broken = !works; }

void find_ask(char what, bool here, double latitude, double longitude, const char *language, const char *words)
{
    (void)here, (void)latitude, (void)longitude, (void)language;
    asked = *words || what == 'a' ? what : 0;
    looks = 0;
}

enum find_state find_look(char **answer)
{
    static char copy[sizeof places + sizeof near + sizeof articles];
    if (!asked) return FIND_NOTHING;
    if (!looks++) return FIND_BUSY;
    strcpy(copy, asked == 'p' ? places : asked == 'n' ? near : asked == 'a' ? street : articles);
    asked = 0;
    *answer = copy;
    return broken ? FIND_FAILED : FIND_DONE;
}
