/* SPDX-License-Identifier: MIT */
#include "acoustic.h"
#include "system.h"
#include <string.h>

#define ONCHIP __onchip
#pragma DATA_SECTION(scratch, ".acoustic_fast")
static union {
    struct { int16_t re[256], im[256]; U32 energy[BANDS+2]; } fft;
    /* Each convolution input has a zero border. Reuse the FFT storage
     * only after all the frames for a match have been extracted. */
    struct { int16_t a[16*10*8], b[12*18*14], weights[288]; } conv;
} scratch;

/* Q14 twiddles, 129 triangular filter pairs, then packed channel records. */
extern const Word acoustic_model[];
enum { FILTER = 256, PARAMETERS = FILTER + 129 };

/* Piecewise-linear log2 in sixteenths, offset later by the input gain. */
static int16_t logarithm(U32 power)
{
    int16_t shift = 0;
    if (!power)
        return -160;
    /* Normalize in coarse steps first. Discard the same low bits
     * as successive single shifts, with no rounding. */
    if (power >= (32UL << 16)) {
        power >>= 16;
        shift = 16;
    }
    if (power >= (32UL << 8)) {
        power >>= 8;
        shift += 8;
    }
    if (power >= (32UL << 4)) {
        power >>= 4;
        shift += 4;
    }
    while (power >= 32) {
        power >>= 1;
        ++shift;
    }
    while (power < 16) {
        power <<= 1;
        --shift;
    }
    return (shift+4)*16 + (int16_t)power-16;
}
/* Four consecutive bit-reversed inputs have offsets 0,128,64,192.
 * The last is always zero in a 160-sample window. */
#pragma DATA_SECTION(bit_reverse, ".voice_tables")
static const Word bit_reverse[64] = {
    0, 32, 16, 48, 8, 40, 24, 56,
    4, 36, 20, 52, 12, 44, 28, 60,
    2, 34, 18, 50, 10, 42, 26, 58,
    6, 38, 22, 54, 14, 46, 30, 62,
    1, 33, 17, 49, 9, 41, 25, 57,
    5, 37, 21, 53, 13, 45, 29, 61,
    3, 35, 19, 51, 11, 43, 27, 59,
    7, 39, 23, 55, 15, 47, 31, 63,
};
void acoustic_frame(int16_t *bands, const int16_t *x, Word shift)
{
    int16_t *re = scratch.fft.re, *im = scratch.fft.im;
    U32 *energy = scratch.fft.energy;
    Word i, j, span, stride;
    /* Fold the first two FFT stages into the input permutation. The first
     * stage halves before the second combines real values and +/-i. */
    for (i=0; i<64; ++i) {
        Word at = bit_reverse[i];
        int16_t low = x[at], high = at<32 ? x[at+128] : 0;
        int16_t a = (low+high)>>1, b = (low-high)>>1, c = x[at+64]>>1;
        Word n = i*4;
        re[n] = a+c;
        im[n] = 0;
        re[n+1] = b;
        im[n+1] = -c;
        re[n+2] = a-c;
        im[n+2] = 0;
        re[n+3] = b;
        im[n+3] = c;
    }
    for (span=4, stride=32; span<256; span*=2, stride/=2) {
        Word scale = (span & 0x55) != 0;
        for (i=0; i<256; i+=span*2) {
            int16_t *r0=re+i, *r1=r0+span, *t0=im+i, *t1=t0+span;
            const Word *tw=acoustic_model;
            for (j=0; j<span; ++j) {
                int16_t c=(int16_t)tw[0], s=(int16_t)tw[1];
                int32_t a=*r0, b=*t0;
                int32_t r=((int32_t)*r1*c - (int32_t)*t1*s + 8192)>>14;
                int32_t t=((int32_t)*t1*c + (int32_t)*r1*s + 8192)>>14;
                *r0++=(int16_t)((a+r)>>scale);
                *t0++=(int16_t)((b+t)>>scale);
                *r1++=(int16_t)((a-r)>>scale);
                *t1++=(int16_t)((b-t)>>scale);
                tw+=2*stride;
            }
        }
    }
    memset(energy, 0, sizeof scratch.fft.energy);
    for (i=0; i<=128; ++i) {
        Word pair=acoustic_model[FILTER+i], weight=pair & 255, left=pair>>8;
        U32 p=((U32)((int32_t)re[i]*re[i]) + (U32)((int32_t)im[i]*im[i]) + 128)>>8;
        U32 right=p*weight;
        energy[left] += (p<<7)-right;
        energy[left+1] += right;
    }
    for (i=0; i<BANDS; ++i)
        bands[i]=logarithm(energy[i+1]) + (int16_t)shift*32;
}

/* Compare shifted views by moving the interpolation one 10 ms hop.
 * Clamp the endpoints to this character. The spectral frames are shared
 * with the splitter and must remain intact across all three passes. */
static void prepare_view(Acoustic *net)
{
    Word count=net->frames;
    Word i,j;
    int16_t *input=scratch.conv.a, peak=-32767;
    memset(input,0,sizeof scratch.conv.a);
    /* Interpolate to a fixed 32 by 24 image. Remove overall gain and
     * retain the 48 dB below the peak. Q4 log power maps directly to Q6. */
    for (i=0; i<32; ++i) {
        Word pos=i*(count-1), lo, rem, hi;
        if (net->view==1)
            pos = pos<31 ? 0 : pos-31;
        else if (net->view==2)
            pos = pos<31*(count-2) ? pos+31 : 31*(count-1);
        lo=pos/31;
        rem=pos%31;
        hi=lo+(rem!=0);
        for (j=0; j<BANDS; ++j) {
            int32_t v=(int32_t)net->bands[lo][j]*(31-rem) + (int32_t)net->bands[hi][j]*rem;
            /* Log power is -160..511 plus at most 15 shifts of 32.
             * Even 31 * 991 + 15 fits the DSP's signed 16-bit divide. */
            int16_t value=(int16_t)(v+15)/31;
            input[(i+1)*26+j+1]=value;
            if (value>peak)
                peak=value;
        }
        if (!(i&7))
            service_audio();
    }
    for (i=0; i<32; ++i)
        for (j=0; j<BANDS; ++j) {
            int16_t *v=&input[(i+1)*26+j+1];
            *v+=128-peak;
            if (*v < -128)
                *v=-128;
        }
    /* Subtract half the mean in each band across the spoken character.
     * This reduces steady coloration from the speaker and microphone. */
    for (j=0; j<BANDS; ++j) {
        int16_t sum=0;
        for (i=0; i<32; ++i) sum+=input[(i+1)*26+j+1];
        for (i=0; i<32; ++i) input[(i+1)*26+j+1]-=(sum+32)>>6;
    }
    net->layer=net->channel=net->current=0;
    net->cursor=PARAMETERS;
}

void acoustic_start(Acoustic *net, Word count)
{
    net->frames=count;
    net->view=0;
    prepare_view(net);
}

/* One output plane per step. Bias includes the rounding half unit.
 * Channel-local shifts fold batch normalization into signed byte weights. */
static int32_t unpack(Acoustic *net, Word n, Word *shift)
{
    const Word *p=acoustic_model + net->cursor;
    int16_t *w=scratch.conv.weights;
    int32_t bias=(int32_t)(((U32)p[0]<<16) | p[1]);
    Word i;
    *shift=p[2];
    p+=3;
    for (i=0; i<n; i+=2) {
        Word pair=*p++;
        w[i]=(int16_t)pair>>8;
        w[i+1]=(int16_t)(pair<<8)>>8;
    }
    net->cursor += 3+(n+1)/2;
    return bias;
}
/* Store channels at adjacent addresses so the DSP can repeat a single
 * multiply-accumulate instruction for an entire filter row. The model
 * uses this order for the weights. Input has a zero border. */
static void plane(Acoustic *net, Word inputs, Word outputs, Word h, Word width, Word pool)
{
    Word stride=(width+2)*inputs, step=pool+1;
    Word out_stride=((width>>pool)+2)*outputs;
    Word x, y, shift, row=3*inputs;
    const int16_t *source=net->layer&1 ? scratch.conv.b : scratch.conv.a;
    int16_t *out=net->layer&1 ? scratch.conv.a : scratch.conv.b;
    int32_t bias=unpack(net,9*inputs,&shift);
    if (!net->channel)
        memset(out,0,out_stride*((h>>pool)+2)*sizeof *out);
    out+=out_stride+outputs+net->channel;
    for (y=0; y<h; y+=step) {
        /* All layer widths are even. Two adjacent pixels share each
         * coefficient, allowing the C55x to issue both MACs together. */
        for (x=0; x<width; x+=2) {
            Word dy;
            int32_t left=0, right=0;
            for (dy=0; dy<step; ++dy) {
                const int16_t *p=source+(y+dy)*stride+x*inputs;
                const ONCHIP int16_t *w=scratch.conv.weights;
                int32_t a=bias, b=bias;
                Word i,k;
                for (i=0; i<3; ++i) {
                    const int16_t *r=p+i*stride, *s=r+inputs;
                    for (k=0; k<row; ++k) {
                        a+=(int32_t)*r++ * *w;
                        b+=(int32_t)*s++ * *w++;
                    }
                }
                if (a>left)
                    left=a;
                if (b>right)
                    right=b;
            }
            if (pool) {
                if (right>left)
                    left=right;
            } else {
                right >>= shift;
                out[(x+1)*outputs]=(int16_t)(right>512 ? 512 : right);
            }
            left >>= shift;
            out[(x>>pool)*outputs]=(int16_t)(left>512 ? 512 : left);
        }
        out+=out_stride;
        service_audio();
    }
}
static void classify(Acoustic *net)
{
    Word i,k,shift;
    const int16_t *w=scratch.conv.weights;
    const int16_t *p=scratch.conv.a;
    int32_t sum=unpack(net,288,&shift);
    for (i=0; i<4; ++i) {
        const int16_t *r=p+((i+1)*5+1)*24;
        for (k=0; k<3*24; ++k)
            sum+=(int32_t)*r++ * *w++;
    }
    net->logits[net->channel]=(int16_t)(sum>>shift);
}
Word acoustic_step(Acoustic *net)
{
    Word limit;
    if (net->layer==5) {
        ++net->view;
        prepare_view(net);
        return 0;
    }
    if (!net->layer) {
        plane(net,1,12,32,24,1);
        limit=12;
    } else if (net->layer==1) {
        plane(net,12,16,16,12,1);
        limit=16;
    } else if (net->layer==2) {
        plane(net,16,24,8,6,0);
        limit=24;
    } else if (net->layer==3) {
        plane(net,24,24,8,6,1);
        limit=24;
    } else {
        Word at, n=net->channel;
        classify(net);
        /* Rank the averaged scores before selecting the six templates.
         * A label can enter the shortlist on either shifted view. */
        if (!net->view)
            net->votes[n]=net->logits[n];
        else {
            net->votes[n]+=net->logits[n];
            if (net->view==2)
                net->logits[n]=(int16_t)(net->votes[n]/3);
        }
        at=n<PICKS ? n : PICKS;
        while (at && net->logits[n]>net->logits[net->choice[at-1]]) {
            if (at<PICKS)
                net->choice[at]=net->choice[at-1];
            --at;
        }
        if (at<PICKS)
            net->choice[at]=n;
        limit=SYMBOL_COUNT;
    }
    if (++net->channel==limit) {
        net->channel=0;
        ++net->layer;
    }
    if (net->layer!=5)
        return 0;
    /* One hop can substantially change a short vowel. Keep its original
     * window. Longer ambiguous sounds get a vote from both neighbours. */
    if (!net->view)
        return net->frames<24 ||
               (int32_t)net->logits[net->choice[0]]-net->logits[net->choice[1]]>=170;
    return net->view==2;
}

/* Two private linear classifiers. The first group shares an "ee" vowel,
 * the second has easily confused fricatives and nasals. Each row contains
 * one Q15 bias and 144 signed coefficients packed high byte first. */
extern const Word letter_model[];
enum { WINDOWS=6, INPUTS=WINDOWS*BANDS, FIRST_GROUP=9, ROWS=15 };

static Word letter_row(Word symbol)
{
    static const char labels[]="BCDEGPTVZFLMNSX";
    Word i;
    for (i=0; i<ROWS; ++i)
        if (symbol==(Word)(labels[i]-'A'+10))
            return i;
    return ROWS;
}

/* Reuse convolution storage after all network views and profile scoring.
 * Repeat boundary frames for short sounds, never read into a neighbour. */
enum { HEAD_VIEW, VOWEL_VIEW, START_VIEW, END_VIEW, LEAD_VIEW, BRIEF_VIEW };
static void letter_features(Acoustic *net, Word view)
{
    int16_t *out=scratch.conv.a, peak=-32767;
    int16_t *envelope=scratch.conv.b;
    Word i, j, w, length=24;
    int start=0;
    if (view==BRIEF_VIEW)
        length=12;
    for (i=0; i<net->frames; ++i) {
        int16_t value=net->bands[i][0];
        for (j=1; j<BANDS; ++j)
            if (value<net->bands[i][j])
                value=net->bands[i][j];
        envelope[i]=value;
        if (peak<value)
            peak=value;
        if (!(i&15))
            service_audio();
    }
    if (view==VOWEL_VIEW || view==START_VIEW) {
        Word end=net->frames;
        while (envelope[start]<=peak-70)
            ++start;
        while (envelope[end-1]<=peak-70)
            --end;
        length=end-start+16;
        start-=8;
        if (view==START_VIEW) {
            start+=2;
            length=12;
        }
    } else if (view==END_VIEW) {
        start=(int)net->frames-18;
        length=18;
    } else if (view==LEAD_VIEW) {
        start=-4;
        length=12;
    }
    for (w=0; w<WINDOWS; ++w) {
        int lo=start+(int)(w*length/WINDOWS);
        int hi=start+(int)((w+1)*length/WINDOWS);
        int t;
        memset(out,0,BANDS*sizeof *out);
        for (t=lo; t<hi; ++t) {
            int at=t<0 ? 0 : t>=(int)net->frames ? (int)net->frames-1 : t;
            const int16_t *band=net->bands[at];
            int16_t reference=peak, floor=-240;
            if (view==LEAD_VIEW && t<0)
                band=net->lead[t+4];
            if (view==END_VIEW) {
                reference=envelope[at];
                floor=-200;
            }
            for (j=0; j<BANDS; ++j) {
                int16_t value=band[j]-reference;
                out[j]+=value < floor ? floor : value;
            }
        }
        for (j=0; j<BANDS; ++j)
            out[j]/=hi-lo;
        out+=BANDS;
        service_audio();
    }
    if (view==VOWEL_VIEW || view==START_VIEW) {
        out=scratch.conv.a;
        for (j=0; j<BANDS; ++j) {
            int sum=0;
            for (w=0; w<WINDOWS; ++w)
                sum+=out[w*BANDS+j];
            for (w=0; w<WINDOWS; ++w)
                out[w*BANDS+j]-=sum/WINDOWS;
        }
    }
}

static int32_t dot_score(const Word *p, int32_t score)
{
    const int16_t *x=scratch.conv.a;
    Word i;
    for (i=0; i<INPUTS; i+=2) {
        Word pair=*p++;
        score+=(int32_t)((int16_t)pair>>8)*x[i];
        score+=(int32_t)((int16_t)(pair<<8)>>8)*x[i+1];
    }
    return score;
}

static int32_t letter_score(Word row)
{
    const Word *p=letter_model+row*(1+INPUTS/2);
    return dot_score(p+1,(int16_t)*p);
}

/* Each Q14 row has a signed 32-bit bias and 144 packed coefficients.
 * Positive scores support the first member of each pair. */
extern const Word pair_model[];
enum { BV_LEAD, BV_VOWEL, CZ_START, FS_END };

static int32_t model_score(const Word *model, Word row)
{
    const Word *p=model+row*(2+INPUTS/2);
    int32_t bias=(int32_t)(int16_t)p[0]*65536L+p[1];
    return dot_score(p+2,bias);
}

static int32_t pair_score(Word row)
{
    return model_score(pair_model,row);
}

/* Each contrast compares the final V26 choice with a nearby alternative.
 * Never chain corrections. If two rivals qualify, prefer stronger evidence.
 * The splitter continues to use the original candidates and logits. */
extern const Word contrast_model[];
void acoustic_review(Acoustic *net, const Word *symbols)
{
    static const char pairs[]="CVBDTPQTJGAKI58A2G071Y";
    static const Word views[]={
        START_VIEW, START_VIEW, START_VIEW, HEAD_VIEW,
        BRIEF_VIEW, BRIEF_VIEW, BRIEF_VIEW, BRIEF_VIEW,
        END_VIEW, VOWEL_VIEW, HEAD_VIEW
    };
    Word i, row, selected=net->promote;
    int32_t high=5734; /* 0.35 in Q14 */
    char winner;
    if (net->close_count<2)
        return;
    winner=ALPHABET[symbols[net->promote]];
    for (row=0; row<LEN(views); ++row) {
        char left=pairs[row*2], right=pairs[row*2+1];
        if (winner!=left && winner!=right)
            continue;
        for (i=0; i<net->close_count; ++i) {
            int32_t score;
            if (ALPHABET[symbols[i]]!=(winner==left ? right : left))
                continue;
            letter_features(net,views[row]);
            score=model_score(contrast_model,row);
            if (winner==left)
                score=-score;
            if (score>high) {
                selected=i;
                high=score;
            }
            service_audio();
            break;
        }
    }
    net->promote=selected;
}

/* Apply at most one comparison against the V25 winner. Index zero is
 * a valid challenger when the original network result was demoted. */
static void pair_vote(Acoustic *net, Word *symbols, int32_t *ranked)
{
    static const char partners[]="BVCZFS";
    Word k,i;
    int32_t score, threshold;
    net->leading=0;
    if (ranked[0]-ranked[1]>=128)
        return;
    for (k=0; k<6; ++k)
        if (symbols[net->promote]==(Word)(partners[k]-'A'+10))
            break;
    if (k==6)
        return;
    for (i=0; i<4 && ranked[0]-ranked[i]<128; ++i) {
        if (symbols[i]!=(Word)(partners[k^1]-'A'+10))
            continue;
        if (k<2) {
            net->leading=1;
            net->challenger=i;
            return;
        }
        if (k<4) {
            letter_features(net,START_VIEW);
            score=pair_score(CZ_START);
            threshold=5571;
        } else {
            letter_features(net,END_VIEW);
            score=pair_score(FS_END);
            threshold=4096;
        }
        if ((k&1 ? score : -score)>threshold)
            net->promote=i;
        return;
    }
}

/* B and V can differ mainly in the 40 ms before the gate opens.
 * Give that onset three votes and the centered vowel one. */
void acoustic_lead_vote(Acoustic *net, const Word *symbols)
{
    int32_t score;
    letter_features(net,LEAD_VIEW);
    score=3L*pair_score(BV_LEAD);
    letter_features(net,VOWEL_VIEW);
    score+=pair_score(BV_VOWEL);
    if ((symbols[net->promote]==('B'-'A'+10) ? -score : score)>21627L)
        net->promote=net->challenger;
    net->leading=0;
}

/* Return a promotion index only. Keep the original classifier's scores
 * and winner intact until all segmentation and retry decisions are final. */
static Word letter_vote(Acoustic *net, Word *symbols, int32_t *ranked)
{
    Word row, i, winner=0, ready=0;
    int32_t high=0;
    if (ranked[0]-ranked[1]>=128)
        return 0;
    row=letter_row(symbols[0]);
    if (row==ROWS)
        return 0;
    for (i=1; i<4 && ranked[0]-ranked[i]<128; ++i) {
        Word next=letter_row(symbols[i]);
        int32_t score;
        if (next==ROWS || (row<FIRST_GROUP)!=(next<FIRST_GROUP))
            continue;
        if (!ready) {
            letter_features(net, row<FIRST_GROUP ? VOWEL_VIEW : HEAD_VIEW);
            high=letter_score(row);
            ready=1;
        }
        score=letter_score(next)-128L*(ranked[0]-ranked[i]);
        if (score>high) {
            high=score;
            winner=i;
        }
        service_audio();
    }
    return winner;
}

/* The profile gets a vote only when an example is close. A distant
 * speaker should not be pulled toward the nearest of several poor fits. */
Word acoustic_rank(Acoustic *net, Word *symbols, Word *uncertain)
{
    Word i, j;
    U32 closest=net->cost[0];
    int32_t ranked[4]={-65536L,-65536L,-65536L,-65536L};
    for (i=1; i<PICKS; ++i)
        if (net->cost[i]<closest)
            closest=net->cost[i];
    for (i=0; i<PICKS; ++i) {
        Word id=net->choice[i];
        int32_t value=net->logits[id];
        if (closest<450) {
            U32 difference=net->cost[i]-closest;
            U32 trust=closest<=250 ? 200 : 450-closest;
            if (difference>256)
                difference=256;
            value-=(int32_t)(difference*trust/400);
        }
        j=4;
        while (j && ranked[j-1]<value) {
            if (j<4) {
                ranked[j]=ranked[j-1];
                symbols[j]=symbols[j-1];
            }
            --j;
        }
        if (j<4) {
            ranked[j]=value;
            symbols[j]=id;
        }
    }
    net->promote=letter_vote(net,symbols,ranked);
    pair_vote(net,symbols,ranked);
    for (i=1; i<4 && ranked[0]-ranked[i]<160; ++i) {}
    net->close_count=i;
    *uncertain=ranked[0]-ranked[1]<128 || ranked[0]<180;
    /* Keep only alternatives close to the profile-adjusted winner. */
    for (i=1; i<4 && ranked[0]-ranked[i]<=64; ++i) {}
    return i;
}
