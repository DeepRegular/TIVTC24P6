/*
**   My EediPlanarFrame class... fast mmx/sse2 YUY2 packed to planar and planar
**   to packed conversions, and always gives 16 bit alignment for all
**   planes.  Supports YV12/YUY2 frames from avisynth, can do any planar format
**   internally.
**
**   Copyright (C) 2005-2006 Kevin Stone
**
**   This program is free software; you can redistribute it and/or modify
**   it under the terms of the GNU General Public License as published by
**   the Free Software Foundation; either version 2 of the License, or
**   (at your option) any later version.
**
**   This program is distributed in the hope that it will be useful,
**   but WITHOUT ANY WARRANTY; without even the implied warranty of
**   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**   GNU General Public License for more details.
**
**   You should have received a copy of the GNU General Public License
**   along with this program; if not, write to the Free Software
**   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*/

#ifndef __EediPlanarFrame_H__
#define __EediPlanarFrame_H__

#include <windows.h>
#include <malloc.h>
#include <stdint.h>
#include "avisynth.h"

#define MIN_PAD 10
#define MIN_ALIGNMENT 16

#define PLANAR_420 1
#define PLANAR_422 2
#define PLANAR_444 3


class EediPlanarFrame
{
private:
  bool useSIMD;
  int ypitch, uvpitch;
  int ywidth, uvwidth;
  int yheight, uvheight;
  uint8_t *y, *u, *v;
  bool EediPlanarFrame::allocSpace(VideoInfo &viInfo);
  bool EediPlanarFrame::allocSpace(int specs[4]);
  int EediPlanarFrame::getCPUInfo();
  int EediPlanarFrame::checkCPU();
  void EediPlanarFrame::checkSSEOSSupport(int &cput);
  void EediPlanarFrame::checkSSE2OSSupport(int &cput);
  void EediPlanarFrame::copyInternalFrom(const PVideoFrame &frame, VideoInfo &viInfo);
  void EediPlanarFrame::copyInternalFrom(EediPlanarFrame &frame);
  void EediPlanarFrame::copyInternalTo(PVideoFrame &frame, VideoInfo &viInfo);
  void EediPlanarFrame::copyInternalTo(EediPlanarFrame &frame);
  void EediPlanarFrame::copyInternalPlaneTo(EediPlanarFrame &frame, uint8_t plane);
  void EediPlanarFrame::conv422toYUY2(uint8_t *py, uint8_t *pu, uint8_t *pv, uint8_t *dst, int pitch1Y, int pitch1UV, int pitch2,
    int width, int height);
  void EediPlanarFrame::conv444toRGB24(uint8_t *py, uint8_t *pu, uint8_t *pv, uint8_t *dst, int pitch1Y, int pitch1UV, int pitch2,
    int width, int height);

public:
  int cpu;
  EediPlanarFrame::EediPlanarFrame(int cpuFlags);
  EediPlanarFrame::EediPlanarFrame(VideoInfo &viInfo, int cpuFlags);
  EediPlanarFrame::~EediPlanarFrame();
  void EediPlanarFrame::createPlanar(int yheight, int uvheight, int ywidth, int uvwidth);
  void EediPlanarFrame::createPlanar(int height, int width, uint8_t chroma_format);
  void EediPlanarFrame::createFromProfile(VideoInfo &viInfo);
  void EediPlanarFrame::createFromFrame(PVideoFrame &frame, VideoInfo &viInfo);
  void EediPlanarFrame::createFromPlanar(EediPlanarFrame &frame);
  void EediPlanarFrame::copyFrom(const PVideoFrame &frame, VideoInfo &viInfo);
  void EediPlanarFrame::copyTo(PVideoFrame &frame, VideoInfo &viInfo);
  void EediPlanarFrame::copyFrom(EediPlanarFrame &frame);
  void EediPlanarFrame::copyTo(EediPlanarFrame &frame);
  void EediPlanarFrame::copyChromaTo(EediPlanarFrame &dst);
  void EediPlanarFrame::copyPlaneTo(EediPlanarFrame &dst, uint8_t plane);
  void EediPlanarFrame::freePlanar();
  uint8_t* EediPlanarFrame::GetPtr(uint8_t plane);
  int EediPlanarFrame::GetWidth(uint8_t plane);
  int EediPlanarFrame::GetHeight(uint8_t plane);
  int EediPlanarFrame::GetPitch(uint8_t plane);
  void EediPlanarFrame::BitBlt(uint8_t *dstp, int dst_pitch, const uint8_t *srcp, int src_pitch, int row_size, int height);
  EediPlanarFrame& EediPlanarFrame::operator=(EediPlanarFrame &ob2);
  void EediPlanarFrame::convYUY2to422(const uint8_t *src, uint8_t *py, uint8_t *pu, uint8_t *pv, int pitch1, int pitch2Y, int pitch2UV,
    int width, int height);
  void EediPlanarFrame::convRGB24to444(const uint8_t *src, uint8_t *py, uint8_t *pu, uint8_t *pv, int pitch1, int pitch2Y, int pitch2UV,
    int width, int height);
};

#endif