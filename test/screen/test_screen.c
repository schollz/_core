#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "golden.h"
#include "../bank_metadata/ff.h"
#include "../../lib/font.h"
#include "../../lib/zeptocore_screen.c"

uint32_t screen_test_now;
SampleList *banks[16];
static SampleInfo infos[16];
static Sample samples[16];
static SampleList bank;
static uint8_t file_data[16][SW_FILE_BYTES];
static int file_size[16], failed_read = -1, failed_close = -1;
static unsigned operations, handles, generation = 1, resident;
static unsigned midi_dispatch_calls;
void midi_poll_foreground(void) { ++midi_dispatch_calls; }
static uint8_t image[ST7789_BUFFER_BYTES];
static bool palette_color[65536];
static uint8_t workspace[512];
uint8_t *metadata_foreground_workspace(void) { return workspace; }
static int32_t starts[2] = {0,4}, stops[2] = {4,8};
bool metadata_ready(unsigned b) { return b == resident; }
unsigned metadata_generation(void) { return generation; }
int metadata_ordinal(unsigned b, unsigned slot) {
  return b < 16 && banks[b] && slot < 16 && (bank.valid_slots & (1u << slot)) ? (int)slot : -1;
}
FRESULT f_open(FIL *f, const char *path, unsigned flags) {
  (void)flags; unsigned b,s; ++operations;
  assert(sscanf(path,"bank%u/%u.0.wav.wfm",&b,&s)==2 && s<16);
  if (file_size[s]<0) return FR_NO_FILE;
  *f=(FIL){.bank=b-1,.slot=s,.size=(size_t)file_size[s],.open=1};
  ++handles; return FR_OK;
}
FRESULT f_read(FIL *f, void *data, UINT count, UINT *got) {
  ++operations; assert(f->open && count <= 512);
  if ((int)f->slot == failed_read) { *got=0; return FR_DISK_ERR; }
  *got=count; memcpy(data,file_data[f->slot],count);return FR_OK;
}
FRESULT f_close(FIL *f) {
  ++operations; assert(f->open && handles); --handles;f->open=0;
  return (int)f->slot == failed_close ? FR_DISK_ERR : FR_OK;
}
bool st7789_init(void) { return true; }
static bool dma_pending;
bool st7789_busy(void) { return dma_pending; }
bool st7789_poll(void) { return true; }
bool st7789_submit_rows(unsigned first,unsigned count,const uint8_t *rows) {
  assert(first+count<=240);
  for(unsigned i=0;i<count*ST7789_ROW_BYTES;i+=2)
    assert(palette_color[(rows[i]<<8)|rows[i+1]]);
  memcpy(image+first*ST7789_ROW_BYTES,rows,count*ST7789_ROW_BYTES);return true;
}
static screen_controls controls;
bool screen_controls_read(char labels[3][SCREEN_KNOB_LABEL_BYTES]) {
  return screen_controls_format(&controls, labels);
}
static void dump_image(const char *path) {
  FILE *out=fopen(path,"wb");assert(out);fprintf(out,"P6\n320 240\n255\n");
  for(unsigned n=0;n<sizeof image;n+=2) {
    unsigned color=((unsigned)image[n]<<8)|image[n+1];
    fputc(((color>>11)&31)*255/31,out);
    fputc(((color>>5)&63)*255/63,out);
    fputc((color&31)*255/31,out);
  }
  fclose(out);
}
static void setup(void) {
  screen_waveforms_cancel(); assert(!handles);
  bank=(SampleList){.num_samples=16,.valid_slots=65535,.sample=samples};
  for(unsigned b=0;b<16;++b) banks[b]=&bank;
  for(unsigned s=0;s<16;++s) {
    infos[s]=(SampleInfo){.size=8,.num_channels=1,.slice_num=2,
      .slice_start=starts,.slice_stop=stops,.filename_index=s,
      .metadata_checksum=sw_info_hash(screen_golden_info,sizeof screen_golden_info)};
    samples[s].snd[0]=&infos[s];
    memcpy(file_data[s],screen_golden_header,64);
    memset(file_data[s]+64,255,384); file_size[s]=448;
  }
  failed_read=failed_close=-1; operations=0;
}
static void finish(void) {
  unsigned calls=0;
  while(screen_waveforms_pending()) {
    unsigned before=operations;
    screen_waveforms_step(screen_test_now,screen_test_now+250000);
    assert(operations-before<=1); assert(++calls<100);
  }
  assert(!handles);
}
int main(int argc,char **argv) {
  for(unsigned v=0;v<256;++v) {
#if ZEPTOCORE_SCREEN_NOCHE
    unsigned rgb=((v&0xf8)<<8)|((v&0xfc)<<3)|(v>>3);
#else
    unsigned rgb=((v*24/255)<<11)|((v*33/255)<<5)|(v*31/255);
#endif
    assert(screen_palette[v]==rgb);
    palette_color[rgb]=true;
  }
  screen_init();
  setup();
  assert(sw_crc32((const uint8_t *)"123456789",9)==0xcbf43926u);
  assert(sw_valid(file_data[0],448,8,44100,2,infos[0].metadata_checksum));
  for(unsigned n=0;n<448;++n) {
    file_data[0][n]^=1;
    assert(!sw_valid(file_data[0],448,8,44100,2,infos[0].metadata_checksum));
    file_data[0][n]^=1;
  }
  for(unsigned n=0;n<448;++n) assert(!sw_valid(file_data[0],n,8,44100,2,infos[0].metadata_checksum));
  screen_waveforms_begin(0,7,0);finish();assert(screen_status.cache_valid==65535);
  setup(); file_size[0]=-1; file_size[2]=447; file_data[3][100]^=1;failed_read=4;failed_close=5;
  screen_waveforms_begin(0,1,0);finish();
  assert(screen_status.cache_valid==(65535u & ~((1u<<0)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<5))));
  setup(); bank.valid_slots=1u<<9;screen_waveforms_begin(0,9,0);finish();
  assert(screen_status.cache_valid==(1u<<9));
  setup();screen_waveforms_begin(0,7,0);
  assert(!screen_waveforms_step(0,250000) && handles==1);
  assert(screen_waveforms_step(250000,250000) && !handles && screen_waveforms_pending());
  finish();assert(screen_status.cache_valid==65535);
  load.pending=true;load.cursor=16;
  assert(screen_waveforms_step(250000,250000) && !load.pending);
  screen_waveforms_begin(1,2,0);assert(screen_status.cache_valid==0);
  screen_waveforms_step(0,250000);screen_waveforms_cancel();assert(!handles);
  setup(); screen_waveforms_begin(0,0,0); finish(); screen_init();
  for (unsigned x=0;x<SW_COLUMNS;++x)
    peaks[0][x]=(uint8_t)(30+(x*17u%210));
  screen_snapshot state={.generation=1,.bank=0,.slot=0,.phase=6,.size=8,.bpm=120,.slice=0,
                         .flags=ZS_VALID|ZS_FORWARD};
  screen_publish(&state); screen_test_now=300000;
  screen_service(screen_test_now);
  assert(drawing_frame && drawing_row==8 && screen_status.frames==0 && midi_dispatch_calls==1);
  screen_snapshot newer=state;newer.phase=2;screen_publish(&newer);
  for(unsigned n=1;n<30;++n) screen_service(screen_test_now+n*1000);
  assert(frame.phase==6 && midi_dispatch_calls==30); // Snapshot changes cannot tear a partially drawn frame.
  screen_publish(&state);
  assert(screen_status.frames==1 && available && boundary_count==2);
  assert(active_first==0 && active_last==144 && playhead==216);
  if(argc>1) dump_image(argv[1]);
  controls=(screen_controls){.volume_percent=50,.cutoff_hz=2000,.stretch_q8=512,
      .sequence_length=16,.pitch_ratio_x100=100,.bpm=120,.sample=1,
      .tunnel_permille=200,.quantization=48,.jump_percent=33,
      .effects_percent=75,.rune=3};
  const char *expected[4][3]={
    {"VOL 50%","LPF 2.0kHz","STRETCH 2.0x"},
    {"SEQ 16","PITCH 1.00x","TEMPO 120"},
    {"SAMPLE 01","TUNNEL 20%","QUANT 1/16"},
    {"JUMP 33%","EFFECTS 75%","RUNE 3"}};
  for(unsigned key=1;key<=4;++key) {
    controls.modifier=key;for(unsigned n=0;n<30;++n)screen_service(300000+key*50000);
    assert(controls_visible);
    for(unsigned knob=0;knob<3;++knob) {
      assert(strcmp(knob_labels[knob],expected[key-1][knob])==0);
      assert(strlen(knob_labels[knob])<=16);
    }
    if(argc>1) {
      char path[512];snprintf(path,sizeof path,"%s-knob-%c.ppm",argv[1],'a'+key-1);
      dump_image(path);
    }
  }
  controls.modifier=0;for(unsigned n=0;n<30;++n)screen_service(550000);assert(!controls_visible);
  char labels[3][SCREEN_KNOB_LABEL_BYTES];
  controls.modifier=1;controls.filter_bypass=true;
  assert(screen_controls_format(&controls,labels) && !strcmp(labels[1],"LPF OFF"));
  controls.filter_bypass=false;controls.cutoff_hz=82;
  assert(screen_controls_format(&controls,labels) && !strcmp(labels[1],"LPF 82Hz"));
  controls.modifier=2;controls.sequence_auto=true;
  assert(screen_controls_format(&controls,labels) && !strcmp(labels[0],"SEQ AUTO"));
  controls.sequence_auto=false;controls.sequence_length=0;
  assert(screen_controls_format(&controls,labels) && !strcmp(labels[0],"SEQ OFF"));
  controls.modifier=3;controls.quantization=144;
  assert(screen_controls_format(&controls,labels) && !strcmp(labels[2],"QUANT 3/16"));
  controls.modifier=0;
  generation=2; screen_service(600000); assert(!available);
  for(unsigned n=1;n<30;++n) screen_service(600000+n*1000);
  state.generation=2;state.flags=0;screen_publish(&state);
  for(unsigned n=0;n<30;++n) screen_service(1000000+n*1000);
  assert(!available && !boundary_count);
  state.flags=ZS_VALID|ZS_FORWARD;screen_publish(&state);
  for(unsigned n=0;n<30;++n) screen_service(1400000+n*1000);
  assert(available && boundary_count==2);
  // Narrow peaks at both ends survive the 384 -> 304 column reduction.
  memset(peaks[0],0,SW_COLUMNS);
  peaks[0][0]=peaks[0][SW_COLUMNS-1]=255;
  state.effects=1u<<14;
  state.flags=ZS_VALID|ZS_STOPPED;
  screen_publish(&state);for(unsigned n=0;n<30;++n)screen_service(1800000);
  assert(heights[0]==WAVE_AMPLITUDE && heights[WAVE_COLUMNS-1]==WAVE_AMPLITUDE);
  assert(heights[1]==0 && !tracking && frame.effects==(1u<<14));
  raster_line(WAVE_MIDDLE-WAVE_AMPLITUDE);
  assert(scratch[WAVE_X]>0 && scratch[WAVE_X+1]==0);
  assert(scratch[WAVE_X+WAVE_COLUMNS-1]>0);
  assert(column(0,0)==0 && column(100,100)==WAVE_COLUMNS &&
         column(101,100)==WAVE_COLUMNS);
  // A snapshot arriving during DMA cannot mutate its source framebuffer.
  uint32_t before_crc=sw_crc32(framebuffer,ST7789_BUFFER_BYTES);
  unsigned before_frames=screen_status.frames;
  dma_pending=true;state.phase=2;screen_publish(&state);
  screen_service(1900000);
  assert(screen_status.frames==before_frames &&
         sw_crc32(framebuffer,ST7789_BUFFER_BYTES)==before_crc);
  dma_pending=false;for(unsigned n=0;n<30;++n)screen_service(1900000);
  assert(screen_status.frames==before_frames+1 && playhead==72);
  // Plain playhead: exactly two columns, with no diamond at its foot.
  tracking=true;frame.effects=0;playhead=WAVE_COLUMNS/2;
  memset(heights,0,sizeof heights);raster_line(WAVE_BOTTOM-7);
  assert(scratch[WAVE_X+playhead]==255 && scratch[WAVE_X+playhead-1]==255);
  assert(scratch[WAVE_X+playhead+1]==0 && scratch[WAVE_X+playhead+3]==0);
  screen_boot_message("READING SD CARD");
  screen_boot_message("INSERT SD CARD");
  puts("PASS: golden codec, all corruption/truncation bytes, sparse slots, IO failures, deadline/resume, cancellation, raster and generation checks");
  free(peaks); peaks=NULL;free(framebuffer);framebuffer=NULL;
}
