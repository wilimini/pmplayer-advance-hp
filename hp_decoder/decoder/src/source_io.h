#ifndef PSP_VIDEO_SOURCE_IO_H
#define PSP_VIDEO_SOURCE_IO_H
#include <wili_log.h>
static void source_memory(const char *phase) {
    const struct mallinfo heap = mallinfo();
    WLOG_I(WLC_MEM, "%s heap_used=%u heap_arena_free=%u system_free=%u system_max=%u", phase,
           (unsigned)heap.uordblks, (unsigned)heap.fordblks, sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
}
typedef struct {
    AVIOContext *io;
    int64_t offset;
    const PspVideoSource *source;
} VideoSourceIO;
static int source_read(void *opaque,uint8_t *buffer,int bytes){
    VideoSourceIO *reader=opaque;
    if(quit_requested)return AVERROR_EXIT;
    if(!reader->source)return AVERROR(EIO);
    int ret=reader->source->read_at(reader->source->opaque,reader->offset,buffer,bytes);
    if(ret>0)reader->offset+=ret;
    return ret>0?ret:ret==0?AVERROR_EOF:AVERROR(EIO);
}
static int64_t source_seek(void *opaque,int64_t offset,int whence){
    VideoSourceIO *reader=opaque;
    if(!reader->source)return AVERROR(EIO);
    if(whence==AVSEEK_SIZE)return reader->source->size;
    whence&=~AVSEEK_FORCE;
    int64_t base=whence==SEEK_SET?0:whence==SEEK_CUR?reader->offset:whence==SEEK_END?reader->source->size:-1;
    if(base<0 || offset < -base || offset>reader->source->size-base)return AVERROR(EINVAL);
    return reader->offset=base+offset;
}
static int source_open_filtered(AVFormatContext **format,const char *path,const PspVideoSource *source,VideoSourceIO *reader,int index_filter){
    memset(reader,0,sizeof(*reader));
    reader->source=source;
    AVDictionary *opts=NULL;
    if(index_filter>0)av_dict_set_int(&opts,"index_filter",index_filter,0);
    /* Disable mov_fix_index() power-of-2 index duplication on long MP4s
     * (single-entry elst time_offset/AAC start_pad still runs in mov_build_index). */
    av_dict_set(&opts,"advanced_editlist","0",0);
    if(!source){
        int ret=avformat_open_input(format,path,NULL,&opts);
        av_dict_free(&opts);
        return ret;
    }
    *format=avformat_alloc_context();
    uint8_t *buffer=av_malloc(32768);
    if(!*format || !buffer){av_dict_free(&opts);av_free(buffer);avformat_free_context(*format);*format=NULL;return AVERROR(ENOMEM);}
    reader->io=avio_alloc_context(buffer,32768,0,reader,source_read,NULL,source->size < 0 ? NULL : source_seek);
    if(!reader->io){av_dict_free(&opts);av_free(buffer);avformat_free_context(*format);*format=NULL;return AVERROR(ENOMEM);}
    if(source->size < 0) {
        reader->io->seekable=0;
        (*format)->probesize=256*1024;
        (*format)->max_analyze_duration=500000;
    }
    (*format)->pb=reader->io;(*format)->flags|=AVFMT_FLAG_CUSTOM_IO;
    int ret=avformat_open_input(format,NULL,NULL,&opts);
    av_dict_free(&opts);
    return ret;
}
static inline int source_open(AVFormatContext **format,const char *path,const PspVideoSource *source,VideoSourceIO *reader){
    return source_open_filtered(format,path,source,reader,0);
}
static void source_close(AVFormatContext **format,VideoSourceIO *reader){
    avformat_close_input(format);
    if(reader->io){av_freep(&reader->io->buffer);avio_context_free(&reader->io);}
}
static int64_t source_origin_us(const AVFormatContext *format) {
    return format->start_time == AV_NOPTS_VALUE ? 0 : format->start_time;
}
static int source_seek_to(AVFormatContext *format, int stream, int64_t target_ms) {
    if (target_ms < 0) target_ms = 0;
    if (format->pb && !(format->pb->seekable & AVIO_SEEKABLE_NORMAL))
        return AVERROR(ENOSYS);
    /* Matroska Cues normally index only the video track; seeking an audio
     * stream index directly triggers a multi-second linear scan from offset 0.
     * Seeking with stream_index=-1 jumps straight to the video Cue cluster. */
    if (format->iformat && format->iformat->name &&
        strstr(format->iformat->name, "matroska")) {
        return av_seek_frame(format, -1, target_ms * 1000 + source_origin_us(format),
                             AVSEEK_FLAG_BACKWARD);
    }
    const int64_t target = av_rescale_q(target_ms * 1000 + source_origin_us(format),
                                       AV_TIME_BASE_Q, format->streams[stream]->time_base);
    return av_seek_frame(format, stream, target, AVSEEK_FLAG_BACKWARD);
}
static int source_start_at(AVFormatContext *format, int stream, int64_t start_ms) {
    if (start_ms <= 0) return 0;
    return source_seek_to(format, stream, start_ms);
}
#endif
