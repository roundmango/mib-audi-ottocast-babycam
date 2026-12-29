Copied from the CarPlay mod (vendor/mib2q-carplay-rgi, ac6817a): the OMX H.264 decoder that
already drives the cluster map on this unit. Only include paths, the log prefix and the two
/tmp marker paths differ from upstream `altscreen_render/sink_omx_qnx.c`, so it can be diffed.
`../cam_present.c` replaces upstream's `screen_egl_present.c` behind the same header.
