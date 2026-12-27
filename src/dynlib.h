/* The kernel's record of a loaded module, from ps5-payload-dev/sdk (crt/kernel.h,
 * GPL-3.0-or-later): SDK 0.43 has the function but not the header. */
#pragma once
typedef struct dynlib_obj
{
    unsigned long next;
    unsigned long path;
    unsigned long unknown0[2];
    unsigned int refcount;
    unsigned long handle;

    unsigned long mapbase;
    unsigned long mapsize;
    unsigned long textsize;

    unsigned long database;
    unsigned long datasize;

    unsigned long unknown1;
    unsigned long unknown1size;

    unsigned long entry;
    unsigned long unknown2;
    unsigned long vaddrbase;

    unsigned int tlsindex;
    unsigned long tlsinit;
    unsigned long tlsinitsize;
    unsigned long tlssize;
    unsigned long tlsoffset;
    unsigned long tlsalign;

    unsigned long pltgot;

    unsigned long unknown3[6];

    unsigned long init;
    unsigned long fini;

    unsigned long eh_frame_hdr;
    unsigned long eh_frame_hdr_size;

    unsigned long eh_frame;
    unsigned long eh_frame_size;

    int status;
    int flags;

    unsigned long unknown4[5];
    unsigned long dynsec;
    unsigned long unknown5[6];  // fingerprint?
} dynlib_obj_t;

int kernel_dynlib_obj(int pid, unsigned int handle, dynlib_obj_t *obj);
