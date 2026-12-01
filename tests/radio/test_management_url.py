"""Verify the displayed admin URL uses the actual IP and a full HTTP URL."""
from pathlib import Path
import subprocess
import tempfile
root=Path(__file__).resolve().parents[2]
text=(root/'components/services/radio/radio_web.c').read_text(encoding='utf-8')
start=text.index('void radio_web_get_url(')
end=text.index('{',start)+1
depth=1
while depth:
    depth+=(text[end]=='{')-(text[end]=='}')
    end+=1
source=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
static bool mdns_service_owned=true;
static char mdns_host[64]="rlcd-radio";
static const char *current_ip="192.168.3.28";
static bool wifi_manager_get_ip(char *out,size_t cap){snprintf(out,cap,"%s",current_ip);return *current_ip!=0;}
'''+text[start:end]+r'''
int main(void){
    char url[96];
    radio_web_get_url(url,sizeof(url));
    assert(!strcmp(url,"http://192.168.3.28/radio/"));
    current_ip="10.0.0.7";radio_web_get_url(url,sizeof(url));
    assert(!strcmp(url,"http://10.0.0.7/radio/"));
    current_ip="";radio_web_get_url(url,sizeof(url));
    assert(!strcmp(url,"http://rlcd-radio.local/radio/"));
    mdns_service_owned=false;radio_web_get_url(url,sizeof(url));assert(!strcmp(url,"/radio/"));
    radio_web_get_url(NULL,0);
    puts("radio management URL: current IP preferred, full HTTP URL, mDNS fallback PASS");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)
    (path/'test.c').write_text(source,encoding='utf-8')
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror',str(path/'test.c'),'-o',str(path/'test')],check=True)
    subprocess.run([str(path/'test')],check=True)
