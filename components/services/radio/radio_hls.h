#pragma once
#include "radio_transport.h"
/* Internal bounded HLS scheduler. fetch(text!=NULL) returns an owned playlist;
 * otherwise it streams one segment through the audio callbacks. resolved is
 * the final URL after redirects, used as the base for relative references. */
typedef radio_stream_result_t (*radio_hls_fetch_fn)(const char *url,
    const radio_transport_callbacks_t *, void *, char **text, char resolved[1024]);
typedef bool (*radio_hls_wait_fn)(unsigned ms,const radio_transport_callbacks_t *,void *);
radio_stream_result_t radio_hls_run(const char *url,
    const radio_transport_callbacks_t *,void *,radio_hls_fetch_fn,radio_hls_wait_fn);
