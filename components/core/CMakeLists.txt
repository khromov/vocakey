# Pure C. Deliberately has no ESP-IDF dependencies (REQUIRES is empty), which
# is what lets test/host compile these same sources natively on a laptop.
idf_component_register(
    SRCS "wav.c" "textnorm.c" "keymap.c" "keymap_us.c" "keymap_uk.c" "keymap_usintl.c"
         "keymap_abnt2.c" "keymap_pt.c" "keymap_es.c" "keymap_esla.c" "keymap_fr.c"
         "keymap_de.c" "keymap_it.c" "keymap_se.c"
         "keymap_semac.c" "keymap_ua.c" "keymap_uamac.c"
         "multipart.c" "sm.c" "formdec.c" "dnsreply.c" "jsonesc.c" "typeplan.c" "pace.c" "undo.c" "tonegate.c" "cleanup.c" "sttresp.c" "phrases.c" "updreq.c" "menukey.c" "devname.c" "audiopath.c" "sleepgate.c" "resetwhy.c" "sttprof.c" "vkserver.c" "seed.c" "sttfmt.c"
    INCLUDE_DIRS "include"
)

# The level stage touches every sample of a clip twice after the button is let go, so its time is the user's wait. At
# ESP-IDF's debug level (-Og, once the project's) its filter is not inlined and it took 29 ms per second of audio on
# the board. -O2 for this one file whatever the project's level. The project's -Os (sdkconfig.defaults) comes with two
# more flags from ESP-IDF that a later -O2 does not undo: -freorder-blocks, which this compiler leaves off at -O2 for
# Xtensa, and -mno-target-align. With them the level stage took 209 ms for a 30 s clip instead of 181; the two
# negations give back the -O2 code byte for byte.
set_source_files_properties("cleanup.c" PROPERTIES COMPILE_OPTIONS "-O2;-fno-reorder-blocks;-mtarget-align")
