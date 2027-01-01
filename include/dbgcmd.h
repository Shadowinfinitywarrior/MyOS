#ifndef DBGCMD_H
#define DBGCMD_H

/* Debug serial console (Phase 0). Poll-driven: call dbgcmd_poll() from an
 * idle loop and dbgcmd_frame_tick() once per composed frame. */

void dbgcmd_poll(void);
void dbgcmd_frame_tick(void);

#endif
