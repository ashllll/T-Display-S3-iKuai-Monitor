#!/usr/bin/env python3
"""Compile the shipped rp5 view with native LVGL; render fixtures and assert behaviour.

Screenshots are written to /tmp/rp5-console-render as .ppm, plus .png when a
Python with Pillow is available (env PYTHON_PNG overrides the search).
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "examples/rp5_widget"
OUT = Path("/tmp/rp5-console-render")
OUT.mkdir(exist_ok=True)

code = r'''
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rp5_view.c"
static rp5_sys_t sys;
static rp5_proxy_t proxy;
static rp5_gw_t gw;
static rp5_curve_t history;
static rp5_link_state_t link_state = RP5_LINK_WAIT;
bool rp5_get_sys(rp5_sys_t *v){*v=sys;return sys.ok&&sys.ts;}
bool rp5_get_proxy(rp5_proxy_t *v){*v=proxy;return proxy.ok&&proxy.ts;}
bool rp5_get_gw(rp5_gw_t *v){*v=gw;return gw.ok&&gw.ts;}
bool rp5_get_curve(rp5_curve_t *v){*v=history;return history.n>0;}
bool rp5_recently_ok(void){return sys.ok;}
rp5_link_state_t rp5_get_link_state(void){return link_state;}
static uint16_t frame[320*170];
static uint64_t sim_ms;
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *p){
 uint16_t *s=(uint16_t*)p;for(int y=a->y1;y<=a->y2;y++)for(int x=a->x1;x<=a->x2;x++)frame[y*320+x]=*s++;
 lv_display_flush_ready(d);
}
// The firmware drives rp5_view_animate() from an LVGL timer at LV_DEF_REFR_PERIOD, so
// the host has to do the same: lv_tick and the motion clock advance together.
static void tick_step(uint32_t ms,uint32_t h){for(uint32_t t=0;t+h<=ms;t+=h){sim_ms+=h;lv_tick_inc(h);rp5_view_animate(sim_ms);lv_timer_handler();}}
static void tick_ms(uint32_t ms){tick_step(ms,16);}
static void set_clock(uint64_t ms){sim_ms=ms;motion_last_ms=ms;}
static const char *shown(chan_t *c){return lv_label_get_text(c->label);}
static int snapshot_count;
static void snapshot(const char *name){
 lv_refr_now(lv_display_get_default());FILE *f=fopen(name,"wb");assert(f);fprintf(f,"P6\n320 170\n255\n");
 for(int i=0;i<320*170;i++){uint16_t v=frame[i];fputc(((v>>11)&31)*255/31,f);fputc(((v>>5)&63)*255/63,f);fputc((v&31)*255/31,f);}fclose(f);
 snapshot_count++;
}
static void check_bounds(lv_obj_t *o){
 if(lv_obj_has_flag(o,LV_OBJ_FLAG_HIDDEN))return;
 lv_area_t a;lv_obj_get_coords(o,&a);
 if(lv_obj_check_type(o,&lv_label_class) && strlen(lv_label_get_text(o))){if(!(a.x1>=0 && a.x2<320 && a.y1>=0 && a.y2<170))fprintf(stderr,"OOB '%s' %d,%d..%d,%d\n",lv_label_get_text(o),(int)a.x1,(int)a.y1,(int)a.x2,(int)a.y2);assert(a.x1>=0 && a.x2<320 && a.y1>=0 && a.y2<170);}
 for(uint32_t i=0;i<lv_obj_get_child_count(o);i++)check_bounds(lv_obj_get_child(o,i));
}
static int visible_pages(void){int n=0;for(int i=0;i<VIEWS;i++)n+=!lv_obj_has_flag(pages[i],LV_OBJ_FLAG_HIDDEN);return n;}
int main(void){
 lv_init();lv_display_t *d=lv_display_create(320,170);static uint16_t buffer[320*170];lv_display_set_color_format(d,LV_COLOR_FORMAT_RGB565);
 lv_display_set_buffers(d,buffer,NULL,sizeof(buffer),LV_DISPLAY_RENDER_MODE_FULL);lv_display_set_flush_cb(d,flush);
 rp5_view_create();
 set_clock(200000);
 rp5_view_refresh(200000,false,"--");snapshot("00-startup.ppm");
 assert(!strcmp(lv_label_get_text(footer),"Waiting for Wi-Fi"));
 assert(!strcmp(lv_label_get_text(temp),"--.- C"));

 // Live sample modelled on the real agent response captured from rp5.
 sys=(rp5_sys_t){.ok=true,.ts=200,.agent_valid=true,.agent_up_s=9,.ex_valid=true,.ex_ok=true,.ex_ms=44,
  .cpu_valid=true,.cpu_pct=25,.mem_valid=true,.mem_pct=15,.temp_valid=true,.temp_c=32.5,
  .load_valid=true,.load1=0.05f,.load5=0.06f,.load15=0.04f,.uptime_valid=true,.uptime_s=344524,
  .disk_valid=true,.disk_pct=9,.freq_valid=true,.freq_mhz=2400};
 proxy=(rp5_proxy_t){.ok=true,.ts=200,.node_valid=true,.delay_valid=true,.delay_ms=931,.conns=185,
  .down_bps=480222,.up_bps=274168,.down_total=82131411675ULL,.up_total=18110322651ULL};
 strcpy(proxy.mode,"rule");strcpy(proxy.node,"BWB | HK 01");
 gw=(rp5_gw_t){.ok=true,.ts=200,.wan_rx=848564,.wan_tx=437307,.lan_rx=13599,.lan_tx=8120,
  .px_rx=1200,.px_tx=900,.leases_valid=true,.leases=6};
 history.n=60;history.head=60%RP5_CURVE_MAX;history.ts=200;
 for(int i=0;i<60;i++){history.sample_ts[i]=142+i;history.down[i]=(uint32_t)(420000+150000*sinf(i*.21)+60000*cosf(i*.63));
  history.up[i]=(uint32_t)(180000+70000*cosf(i*.27)+30000*sinf(i*.58));}

 // First live sample snaps into place: a dash must never roll through the numbers
 // on its way to a reading.
 rp5_view_refresh(200160,true,"192.168.0.101");
 assert(!strcmp(shown(&ch_cpu),"25%"));assert(!strcmp(shown(&ch_temp),"32.5 C"));
 assert(!strcmp(shown(&ch_delay),"931 ms"));

 uint64_t clock=200260;
 for(int page=0;page<VIEWS;page++){
  set_clock(clock);rp5_view_refresh(clock,true,"192.168.0.101");clock+=260;tick_ms(260);
  lv_obj_update_layout(lv_screen_active());check_bounds(lv_screen_active());
  assert(rp5_view_page()==page);assert(visible_pages()==1);
  char file[32];snprintf(file,sizeof(file),"%02d-%s.ppm",page+1,titles[page]);snapshot(file);
  rp5_view_step(1);
 }
 // The 60 s window peaks at 630 kB/s -> 5040 kbps, so the axis rounds to the next
 // 1-2-5 step and each of the three grid lines lands on 2 Mbps.
 assert(!strcmp(lv_label_get_text(traffic_scale),"8.0 Mbps"));
 rp5_view_home();
 assert(!strcmp(lv_label_get_text(temp),"32.5 C"));
 assert(!strcmp(lv_label_get_text(cpu),"25%"));
 assert(!strcmp(lv_label_get_text(memory),"15%"));
 assert(!strcmp(lv_label_get_text(load),"load 0.05 / 0.06 / 0.04"));
 assert(!strcmp(lv_label_get_text(uptime),"3d 23h 42m"));
 assert(!strcmp(lv_label_get_text(disk),"9%"));
 assert(!strcmp(lv_label_get_text(freq),"2.4 GHz"));
 assert(!strcmp(lv_label_get_text(agent),"9s"));
 assert(!strcmp(lv_label_get_text(collector),"Collector ok | 44 ms"));
 rp5_view_step(1);
 assert(!strcmp(lv_label_get_text(px_node),"BWB | HK 01"));
 assert(!strcmp(lv_label_get_text(px_delay),"931 ms"));
 assert(!strcmp(lv_label_get_text(px_conns),"185 connections"));
 assert(!strcmp(lv_label_get_text(px_mode),"rule"));
 rp5_view_step(1);
 assert(!strcmp(lv_label_get_text(rates[0]),"6.8 Mbps"));
 assert(strstr(lv_label_get_text(lan_line),"LAN 109 kbps"));
 // Page wrap in both directions, and home clamps back to page 0.
 rp5_view_step(1);assert(rp5_view_page()==0);
 rp5_view_step(-1);assert(rp5_view_page()==2);
 rp5_view_home();assert(rp5_view_page()==0);

 // Formatting helpers keep their units at the boundaries.
 char unit[32];
 format_rate(12500000,unit,sizeof(unit));assert(!strcmp(unit,"100.0 Mbps"));
 format_rate(125000000,unit,sizeof(unit));assert(!strcmp(unit,"1.00 Gbps"));
 format_rate(1000,unit,sizeof(unit));assert(!strcmp(unit,"8 kbps"));
 format_bytes(82131411675ULL,unit,sizeof(unit));assert(!strcmp(unit,"82.1 GB"));
 format_bytes(4321,unit,sizeof(unit));assert(!strcmp(unit,"4 kB"));

 // The axis step is 1-2-5 and always rounds upward, so step*rows can never sit below
 // the peak that asked for it (§5.3 plus the 1 Mbps floor).
 assert(nice_step(1000)==1000);assert(nice_step(1225)==2000);
 assert(nice_step(4300)==5000);assert(nice_step(9800)==10000);
 assert(nice_step(0)==SCALE_MIN_STEP);assert(nice_step(100)==SCALE_MIN_STEP);
 for(int32_t x=1;x<20000000;x*=3)assert(nice_step(x)>=x);
 // A sub-zero temperature used to be swallowed by the old negative-value sentinel.
 sys.temp_c=-12.5f;
 set_clock(clock);rp5_view_refresh(clock,true,"192.168.0.101");clock+=1200;tick_ms(1200);
 assert(!strcmp(shown(&ch_temp),"-12.5 C"));
 sys.temp_c=32.5f;
 // Proxy delay saturates instead of overflowing the Q16 accumulator.
 proxy.delay_valid=false;
 set_clock(clock);rp5_view_refresh(clock,true,"192.168.0.101");
 assert(!strcmp(shown(&ch_delay),"-- ms"));
 proxy.delay_valid=true;proxy.delay_ms=600000;
 rp5_view_refresh(clock,true,"192.168.0.101");
 assert(!strcmp(shown(&ch_delay),"9999 ms"));

 // A degraded agent keeps the display honest: no numbers, an explicit reason.
 sys.ok=false;proxy.ok=false;gw.ok=false;link_state=RP5_LINK_TIMEOUT;
 tick_ms(300);  // let the page transition land before the snapshot
 set_clock(210000);clock=210000;rp5_view_refresh(210000,true,"192.168.0.101");tick_ms(400);clock+=400;
 assert(lv_obj_get_width(bars[0])==0);assert(lv_obj_get_width(bars[1])==0);
 snapshot("04-no-data.ppm");
 assert(!strcmp(lv_label_get_text(cpu),"--%"));
 assert(!strcmp(lv_label_get_text(temp),"--.- C"));
 assert(!strcmp(lv_label_get_text(footer),"Agent request timed out"));
 assert(!lv_obj_has_flag(traffic.empty,LV_OBJ_FLAG_HIDDEN));
 assert(lv_chart_get_y_array(traffic.obj,traffic.rx)[0]==LV_CHART_POINT_NONE);
 sys.ok=true;proxy.ok=true;gw.ok=true;link_state=RP5_LINK_ONLINE;
 set_clock(211000);clock=211000;rp5_view_refresh(211000,true,"192.168.0.101");
 assert(!strcmp(lv_label_get_text(status),"Connected"));

 // Chart X values follow real seconds, and a >10 s hole breaks the line.
 history=(rp5_curve_t){0};history.n=3;history.head=3;history.ts=212;
 history.sample_ts[0]=190;history.sample_ts[1]=192;history.sample_ts[2]=211;
 history.down[0]=history.down[1]=history.down[2]=100000;
 history.up[0]=history.up[1]=history.up[2]=50000;
 rp5_view_home();rp5_view_step(1);rp5_view_step(1);
 set_clock(212000);rp5_view_refresh(212000,true,"192.168.0.101");
 int32_t w=lv_obj_get_content_width(traffic.obj);
 assert(lv_chart_get_x_array(traffic.obj,traffic.rx)[0]==w+(190*w/WINDOW_SEC)-((int64_t)212000*w/(WINDOW_SEC*1000)));
 // 190 -> 192 continues; 192 -> 211 is a gap, so the newer point is dropped.
 assert(lv_chart_get_y_array(traffic.obj,traffic.rx)[1]!=LV_CHART_POINT_NONE);
 assert(lv_chart_get_y_array(traffic.obj,traffic.rx)[2]==LV_CHART_POINT_NONE);
 // Animation advances the same timeline without rewriting sample values.
 int32_t before=lv_chart_get_x_array(traffic.obj,traffic.rx)[0];
 tick_ms(500);
 assert(lv_chart_get_x_array(traffic.obj,traffic.rx)[0]<before);
 assert(lv_chart_get_y_array(traffic.obj,traffic.rx)[0]==100000*8/1000);
 snapshot("05-scrolled.ppm");

 // Data refreshes roll the numbers and grow the bars from one shared accumulator.
 int32_t bar_before=lv_obj_get_width(bars[0]);
 sys.cpu_pct=80;sys.mem_pct=40;
 set_clock(213000);rp5_view_refresh(213000,true,"192.168.0.101");
 assert(!strcmp(lv_label_get_text(cpu),"25%"));
 tick_ms(200);
 // Mid-roll after ~1.3 tau: the reading has left 25 but is not at 80 yet, and the bar
 // is at the number the text shows (§6.7 one quantity, one animation), so a second
 // curve with its own phase would put them more than a couple of pixels apart here.
 assert(strcmp(lv_label_get_text(cpu),"25%")&&strcmp(lv_label_get_text(cpu),"80%"));
 int32_t mid_pct=atoi(lv_label_get_text(cpu));
 assert(labs(lv_obj_get_width(bars[0])-mid_pct*126/100)<=2);
 assert(mid_pct>25&&mid_pct<80);
 tick_ms(750);
 assert(!strcmp(lv_label_get_text(cpu),"80%"));
 assert(lv_obj_get_width(bars[0])==(int32_t)(80*1.26f));
 assert(bar_before<lv_obj_get_width(bars[0]));
 // A page switch slides the incoming page in from its side and fades it up.
 rp5_view_home();
 assert(lv_obj_get_style_translate_x(pages[1],0)==0);
 rp5_view_step(1);
 assert(lv_obj_get_style_translate_x(pages[1],0)==PAGE_SLIDE);
 tick_ms(112);   // half way through the 240 ms ease_in_out
 int32_t mid=lv_obj_get_style_translate_x(pages[1],0);
 assert(mid>0&&mid<PAGE_SLIDE);
 assert(lv_obj_get_style_opa(pages[1],0)>0&&lv_obj_get_style_opa(pages[1],0)<LV_OPA_COVER);
 tick_ms(200);
 assert(lv_obj_get_style_translate_x(pages[1],0)==0);
 assert(lv_obj_get_style_opa(pages[1],0)==LV_OPA_COVER);

 // §3.2 calibration: one tau covers 63.2% of the gap.
 set_clock(sim_ms);ch_cpu.value=0;ch_cpu.target=100<<16;tick_ms(160);
 int32_t one_tau=ch_cpu.value;
 assert(one_tau>=(int32_t)(0.62*6553600)&&one_tau<=(int32_t)(0.68*6553600));
 // Frame-rate independence: 5, 16, 20, 70 and 100 ms stepping over the same 700 ms
 // must land on the same displayed reading. That is the whole reason for the
 // dt-aware alpha. 70 ms is not made up: it is the frame period measured on hardware
 // (~14 fps), so it has to stay inside DT_MAX_MS or the clamp steals convergence.
 int readings[5];uint32_t steps_ms[]={5,16,20,70,100};
 for(int i=0;i<5;i++){
  set_clock(sim_ms);ch_cpu.value=0;ch_cpu.target=100<<16;tick_step(700,steps_ms[i]);
  readings[i]=ch_cpu.value;
  assert(!strcmp(lv_label_get_text(cpu),"99%"));
 }
 assert(labs(readings[0]-readings[1])<2*65536&&labs(readings[2]-readings[1])<2*65536);
 assert(labs(readings[3]-readings[0])<2*65536&&labs(readings[4]-readings[0])<2*65536);
 // A gap longer than the table clamps low: late, never past the target.
 set_clock(sim_ms);ch_cpu.value=0;ch_cpu.target=100<<16;tick_step(200,200);
 assert(ch_cpu.value<ch_cpu.target&&ch_cpu.value>0);
 // §3.4 snap floor: below half a displayed LSB the value is committed in one frame
 // instead of crawling the last few percent at 10 Hz forever.
 set_clock(sim_ms);ch_cpu.value=ch_cpu.target-26000;rp5_view_animate(sim_ms+16);
 assert(ch_cpu.value==ch_cpu.target);

 assert(snapshot_count==6);
 puts("PASS: rp5 view, 3-page navigation, bounds, empty/degraded state, rate units, time-mapped chart");
}
'''

(OUT / "render.c").write_text(code)
(OUT / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.16)
project(rp5_console_preview C CXX)
set(LV_CONF_PATH "{APP}/components/lv_conf.h" CACHE STRING "" FORCE)
set(LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
add_subdirectory("{APP}/managed_components/lvgl__lvgl" lvgl)
add_executable(render render.c "{APP}/src/fonts/ui_font_lato_12.c" "{APP}/src/fonts/ui_font_lato_20.c")
target_include_directories(render PRIVATE "{APP}/src")
target_link_libraries(render PRIVATE lvgl m)
''')
for cmd in (["cmake", "-S", str(OUT), "-B", str(OUT / "build")],
            ["cmake", "--build", str(OUT / "build"), "--target", "render", "-j", "8"],
            [str(OUT / "build/render")]):
    subprocess.run(cmd, cwd=OUT, check=True)

# Convert the framebuffer dumps to PNG for review when Pillow is reachable.
png_python = None
for candidate in (os.environ.get("PYTHON_PNG"), sys.executable, shutil.which("python3")):
    if not candidate or not Path(candidate).exists():
        continue
    probe = subprocess.run([candidate, "-c", "import PIL"], capture_output=True)
    if probe.returncode == 0:
        png_python = candidate
        break
convert = 'import sys,glob;from PIL import Image\nfor p in glob.glob(sys.argv[1]+"/*.ppm"):Image.open(p).save(p[:-4]+".png")'
if png_python:
    subprocess.run([png_python, "-c", convert, str(OUT)], check=True)
    print("\n".join(str(p) for p in sorted(OUT.glob("*.png"))))
else:
    print("PPM written; set PYTHON_PNG to a Python with Pillow to convert to PNG")
print(OUT)
