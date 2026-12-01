#include "radio_hls.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Text is bounded by HTTP to 64 KiB. Keep references into that text instead of
 * allocating a URL-sized buffer for every segment. */
typedef struct { char *uri; bool discontinuity; } segment_t;
typedef struct {
    segment_t segments[128]; size_t count;
    uint64_t sequence; unsigned target_ms; bool end;
    char *variant;
} playlist_t;

static bool resolve_url(const char *base,const char *ref,char out[1024])
{
    const char *scheme=strstr(base,"://");
    if(!scheme||!ref||!*ref) return false;
    int n;
    if(!strncasecmp(ref,"https://",8)||!strncasecmp(ref,"http://",7)) n=snprintf(out,1024,"%s",ref);
    else if(!strncmp(ref,"//",2)) n=snprintf(out,1024,"%.*s:%s",(int)(scheme-base),base,ref);
    else if(ref[0]=='?'||ref[0]=='#') {
        const char *cut=base+strcspn(base,ref[0]=='?'?"?#":"#");
        n=snprintf(out,1024,"%.*s%s",(int)(cut-base),base,ref);
    } else {
        /* Reject unsupported URI schemes and backslash authority ambiguities. */
        size_t first=strcspn(ref,"/?#");
        if(memchr(ref,':',first)||strchr(ref,'\\')) return false;
        const char *authority=scheme+3;
        const char *end=authority+strcspn(authority,"/?#");
        if(ref[0]=='/') n=snprintf(out,1024,"%.*s%s",(int)(end-base),base,ref);
        else {
            const char *path=end;
            const char *path_end=path+strcspn(path,"?#");
            const char *slash=path_end;
            while(slash>path&&slash[-1]!='/') --slash;
            if(slash==path) n=snprintf(out,1024,"%.*s/%s",(int)(end-base),base,ref);
            else n=snprintf(out,1024,"%.*s%s",(int)(slash-base),base,ref);
        }
    }
    if(n<0||n>=1024||!radio_transport_url_valid(out)) return false;
    /* RFC3986 dot segments in paths, preserving the query and percent escapes. */
    char temp[1024]; strcpy(temp,out);
    char *start=strstr(temp,"://")+3; start+=strcspn(start,"/?#");
    if(*start!='/') return true;
    char *tail=start+strcspn(start,"?#");
    char suffix[1024];strcpy(suffix,tail);*tail=0;
    size_t prefix=(size_t)(start-temp),used=prefix;
    memcpy(out,temp,prefix);out[used++]='/';
    char *p=start+1;
    while(*p){
        char *e=strchr(p,'/');if(!e)e=p+strlen(p);
        size_t len=(size_t)(e-p);
        if(len==2&&!memcmp(p,"..",2)) {
            if(used>prefix+1){--used;while(used>prefix+1&&out[used-1]!='/')--used;}
        } else if(!(len==1&&*p=='.')) {
            memcpy(out+used,p,len);used+=len;
            if(*e)out[used++]='/';
        }
        p=*e?e+1:e;
    }
    out[used]=0;
    if(used+strlen(suffix)>=1024)return false;
    strcpy(out+used,suffix);return true;
}

static radio_stream_result_t parse(char *text,playlist_t *p)
{
    memset(p,0,sizeof(*p));p->target_ms=2000;
    if(!strncmp(text,"\xef\xbb\xbf",3))text+=3;
    if(strncmp(text,"#EXTM3U",7)|| (text[7]&&text[7]!='\r'&&text[7]!='\n')) return RADIO_STREAM_INVALID;
    bool variant=false,discontinuity=false,media=false;
    char *line=text;
    while(line&&*line){
        char *next=strchr(line,'\n');if(next)*next++=0;
        size_t len=strlen(line);while(len&&isspace((unsigned char)line[len-1]))line[--len]=0;
        if(!strncmp(line,"#EXT-X-KEY:",11)&&strcmp(line+11,"METHOD=NONE"))return RADIO_STREAM_UNSUPPORTED;
        if(!strncmp(line,"#EXT-X-MAP:",11)||!strncmp(line,"#EXT-X-BYTERANGE:",17)||
           !strncmp(line,"#EXT-X-I-FRAMES-ONLY",19))return RADIO_STREAM_UNSUPPORTED;
        if(!strncmp(line,"#EXT-X-MEDIA-SEQUENCE:",22)){
            char *end;errno=0;unsigned long long seq=strtoull(line+22,&end,10);
            if(errno||end==line+22||*end||line[22]=='-')return RADIO_STREAM_INVALID;
            p->sequence=seq;
        } else if(!strncmp(line,"#EXT-X-TARGETDURATION:",22)){
            char *end;unsigned long v=strtoul(line+22,&end,10);
            if(*end||v==0||v>120)return RADIO_STREAM_INVALID;
            p->target_ms=(unsigned)v*1000;
        } else if(!strncmp(line,"#EXT-X-STREAM-INF:",18))variant=true;
        else if(!strcmp(line,"#EXT-X-DISCONTINUITY"))discontinuity=true;
        else if(!strcmp(line,"#EXT-X-ENDLIST"))p->end=true;
        else if(!strncmp(line,"#EXTINF:",8))media=true;
        else if(*line&&*line!='#'){
            if(variant){if(!p->variant)p->variant=line;variant=false;}
            else {
                if(!media||p->count==128)return RADIO_STREAM_INVALID;
                p->segments[p->count++]=(segment_t){line,discontinuity};
                discontinuity=false;media=false;
            }
        }
        line=next;
    }
    if(p->count&&p->variant)return RADIO_STREAM_INVALID;
    if(p->count&&p->sequence>UINT64_MAX-p->count)return RADIO_STREAM_INVALID;
    return (p->count||p->variant)?RADIO_STREAM_OK:RADIO_STREAM_INVALID;
}

radio_stream_result_t radio_hls_run(const char *url,const radio_transport_callbacks_t *cb,
    void *ctx,radio_hls_fetch_fn fetch,radio_hls_wait_fn wait)
{
    if(!radio_transport_url_valid(url)||!cb||!fetch||!wait)return RADIO_STREAM_INVALID;
    struct hls_state { playlist_t playlist;char current[1024],resolved[1024],segment[1024]; };
    struct hls_state *state=calloc(1,sizeof(*state));
    if(!state)return RADIO_STREAM_NO_MEMORY;
    char *current=state->current,*resolved=state->resolved,*segment=state->segment;
    strcpy(current,url);uint64_t next_sequence=0;bool started=false;
    unsigned depth=0,stale=0;
    unsigned failed_attempts=0;
    bool reset_needed=false;
    playlist_t *p=&state->playlist;
    radio_stream_result_t result=RADIO_STREAM_OK;
    for(;;){
        if(cb->cancelled&&cb->cancelled(ctx)){result=RADIO_STREAM_CANCELLED;break;}
        char *text=NULL;result=fetch(current,cb,ctx,&text,resolved);
        if(result!=RADIO_STREAM_OK){free(text);break;}
        if(!text){result=RADIO_STREAM_NO_MEMORY;break;}
        result=parse(text,p);
        if(result!=RADIO_STREAM_OK){free(text);break;}
        if(p->variant){
            if(++depth>3||!resolve_url(resolved,p->variant,current)){free(text);result=RADIO_STREAM_INVALID;break;}
            free(text);continue;
        }
        /* Continue using the redirected media URL on refresh. */
        strcpy(current,resolved);bool progressed=false,refresh=false;
        for(size_t i=0;i<p->count;++i){
            uint64_t seq=p->sequence+i;
            if(started&&seq<next_sequence)continue;
            if(!resolve_url(resolved,p->segments[i].uri,segment)){result=RADIO_STREAM_INVALID;break;}
            bool gap=started&&seq>next_sequence;
            if(reset_needed||(started&&(gap||p->segments[i].discontinuity))) {
                if(!cb->discontinuity||!cb->discontinuity(ctx)){result=RADIO_STREAM_NETWORK;break;}
                reset_needed=false;
            }
            result=fetch(segment,cb,ctx,NULL,resolved);
            /* The segment fetch writes resolved; restore the playlist base. */
            strcpy(resolved,current);
            if(result==RADIO_STREAM_NETWORK||result==RADIO_STREAM_HTTP){
                /* A live playlist may have expired while its older segments
                 * were consumed. Refresh before retrying the URL; if the
                 * sequence has advanced the normal gap barrier skips it. */
                ++failed_attempts;
                if(failed_attempts>2)break;
                reset_needed=true;refresh=true;result=RADIO_STREAM_OK;break;
            }
            if(result!=RADIO_STREAM_OK)break;
            failed_attempts=0;
            next_sequence=seq+1;started=true;progressed=true;
        }
        bool end=p->end;unsigned delay=p->target_ms/2;
        if(delay<250)delay=250;
        if(delay>15000)delay=15000;
        free(text);
        if(refresh)continue;
        if(result!=RADIO_STREAM_OK||end)break;
        stale=progressed?0:stale+1;
        if(stale>=6){result=RADIO_STREAM_NETWORK;break;}
        /* Backpressure may make downloading a batch take its entire playback
         * duration. Refresh immediately after progress; sleep only when the
         * server has no new segments, avoiding a gap after every batch. */
        if(!progressed&&!wait(delay,cb,ctx)){result=RADIO_STREAM_CANCELLED;break;}
    }
    free(state);return result;
}
