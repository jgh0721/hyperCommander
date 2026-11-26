#pragma once

/// 외부 라이브러리
#include <jpeglib.h>

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QImage>
#include <csetjmp>

namespace hc::document
{
    // The source manager suspends at chunk boundaries and retains the bytes
    // libjpeg may revisit when it resumes an incomplete MCU.
    class JpegStreamPreview
    {
    public:
        ~JpegStreamPreview() { if(decoder_.mem)jpeg_destroy_decompress(&decoder_); }
        bool Append(const uchar* Bytes,qsizetype Length,QSize Bounds,QImage& Output)
        {
            if(setjmp(jump_))return false;
            if(!decoder_.mem) {
                decoder_.err=jpeg_std_error(&error_);
                decoder_.client_data=this;
                error_.error_exit=[](j_common_ptr Info){std::longjmp(static_cast<JpegStreamPreview*>(Info->client_data)->jump_,1);};
                jpeg_create_decompress(&decoder_);
                source_.init_source=[](j_decompress_ptr){};
                source_.term_source=[](j_decompress_ptr){};
                source_.fill_input_buffer=[](j_decompress_ptr)->boolean{return FALSE;};
                source_.skip_input_data=[](j_decompress_ptr Decoder,long Count){
                    if(Count<=0)return;
                    auto& S=*static_cast<JpegStreamPreview*>(Decoder->client_data);
                    const auto Taken=std::min(size_t(Count),S.source_.bytes_in_buffer);
                    S.source_.next_input_byte+=Taken;S.source_.bytes_in_buffer-=Taken;
                    S.skip_=size_t(Count)-Taken;
                };
                source_.resync_to_restart=jpeg_resync_to_restart;
                decoder_.src=&source_;
            }
            const auto Skip=std::min(skip_,size_t(Length));skip_-=Skip;
            if(source_.bytes_in_buffer)input_=input_.right(qsizetype(source_.bytes_in_buffer));
            else input_.clear();
            input_.append(reinterpret_cast<const char*>(Bytes+Skip),Length-qsizetype(Skip));
            source_.next_input_byte=reinterpret_cast<const JOCTET*>(input_.constData());
            source_.bytes_in_buffer=size_t(input_.size());
            if(!header_) {
                if(jpeg_read_header(&decoder_,TRUE)==JPEG_SUSPENDED)return true;
                if(!decoder_.image_width || !decoder_.image_height ||
                    quint64(decoder_.image_width)*decoder_.image_height>256ull*1024*1024 ||
                    decoder_.num_components>3 || decoder_.data_precision!=8)return false;
                decoder_.out_color_space=JCS_EXT_RGBA;
                decoder_.buffered_image=decoder_.progressive_mode;
                for(unsigned D:{8u,4u,2u,1u}) {
                    decoder_.scale_num=1;decoder_.scale_denom=D;jpeg_calc_output_dimensions(&decoder_);
                    if(int(decoder_.output_width)>=Bounds.width() || int(decoder_.output_height)>=Bounds.height() || D==1)break;
                }
                if(quint64(decoder_.output_width)*decoder_.output_height>16ull*1024*1024)return false;
                header_=true;
            }
            if(!started_) {
                if(!jpeg_start_decompress(&decoder_))return true;
                image_=QImage(int(decoder_.output_width),int(decoder_.output_height),QImage::Format_RGBA8888);
                if(image_.isNull())return false;
                image_.fill(Qt::transparent);started_=true;
            }
            if(decoder_.buffered_image && !outputStarted_) {
                while(decoder_.input_scan_number<2 && !jpeg_input_complete(&decoder_))
                    if(jpeg_consume_input(&decoder_)==JPEG_SUSPENDED)return true;
                if(!jpeg_start_output(&decoder_,1))return true;
                outputStarted_=true;
            }
            const auto Before=decoder_.output_scanline;
            while(decoder_.output_scanline<decoder_.output_height) {
                JSAMPROW Row=image_.scanLine(int(decoder_.output_scanline));
                if(!jpeg_read_scanlines(&decoder_,&Row,1))break;
            }
            if(decoder_.output_scanline>Before) {
                Output=image_;
                if(Output.width()>Bounds.width() || Output.height()>Bounds.height())Output=Output.scaled(Bounds,Qt::KeepAspectRatio);
            }
            return decoder_.output_scanline<decoder_.output_height;
        }
    private:
        jpeg_decompress_struct decoder_{};
        jpeg_error_mgr error_{};
        jpeg_source_mgr source_{};
        std::jmp_buf jump_;
        QByteArray input_;
        QImage image_;
        size_t skip_=0;
        bool header_=false,started_=false,outputStarted_=false;
    };
}
