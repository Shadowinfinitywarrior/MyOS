#include "libc.h"

/* Memory hog: allocate 1 MiB chunks (touching every page so demand paging
 * backs them) until malloc fails. Exercises heap growth, demand paging and
 * the OOM path: once the machine runs out of frames the kernel's OOM killer
 * should terminate this process (newest, lowest-priority user victim) and
 * myinit should reap it. */
int main(int argc, char **argv) {
    (void)argc; (void)argv;

    size_t chunk = 1024 * 1024;
    int chunks = 0;

    /* Sampled first pages so the hog re-touches memory it allocated long ago:
     * that drives swap page-ins, not just page-outs. */
    enum { SAMPLES = 64 };
    char *samples[SAMPLES];

    while (1) {
        char *p = malloc(chunk);
        if (!p) {
            printf_simple("memhog: allocation failed after %d MiB\n", chunks);
            return 3;
        }
        for (size_t i = 0; i < chunk; i += 4096) p[i] = 1;
        if (chunks < SAMPLES) samples[chunks] = p;
        else samples[chunks % SAMPLES] = p;
        chunks++;
        if ((chunks % 64) == 0) {
            printf_simple("memhog: %d MiB allocated\n", chunks);
            /* Re-touch a few old pages: each one faults back in if the
             * kernel swapped it out under memory pressure. */
            for (int k = 0; k < SAMPLES; k += 8)
                if (samples[k]) samples[k][0] = 2;
        }
    }
    return 0;
}