// SPDX-License-Identifier: GPL-2.0
/*
 * Board test for the BL808 CSI capture driver with the TSRC test pattern.
 *
 *   csi-test [-f yuyv|nv12|ba81|ba10] [-w W] [-h H] [-p 0|1|2] [-n frames]
 *            [-b buffers] [-o out.raw] [-d /dev/videoN] [-s /dev/v4l-subdevN]
 *
 * Sets the pattern on the receiver subdev, matches the subdev format to the
 * video format, streams, and prints per-frame sequence, interval and the
 * first words. Saves the last frame with -o.
 *
 * Build: riscv64-linux-gnu-gcc -O2 -static -o csi-test csi-test.c
 * Copy to the board with ssh 'cat > csi-test' (no sftp-server there).
 *
 * "untouched words" counts 0xeeeeeeee words left from the guard fill. In
 * the 8-bit formats (nv12, ba81) the counter pattern's line 238 is 0xee
 * itself, so one line (width / 4 words) always shows up: that is expected.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>

#define NBUF_MAX 8

static void die(const char *what)
{
	fprintf(stderr, "%s: %s\n", what, strerror(errno));
	exit(1);
}

static int find_node(const char *prefix, const char *name, char *out)
{
	char path[64], buf[64];
	int i, fd, n;

	for (i = 0; i < 16; i++) {
		snprintf(path, sizeof(path), "/sys/class/%s%d/name", prefix, i);
		fd = open(path, O_RDONLY);
		if (fd < 0)
			continue;
		n = read(fd, buf, sizeof(buf) - 1);
		close(fd);
		if (n > 0 && !strncmp(buf, name, strlen(name))) {
			snprintf(out, 64, "/dev/%s%d",
				 strchr(prefix, '/') + 1, i);
			return 0;
		}
	}
	return -1;
}

int main(int argc, char **argv)
{
	const char *fmtname = "yuyv", *out = NULL;
	char vdev[64] = "", sdev[64] = "";
	unsigned int w = 640, h = 480, nframes = 10, nbuf = 3, i;
	int pattern = 1, opt, vfd, sfd;
	uint32_t fourcc, code;
	struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct v4l2_subdev_format sf = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
	struct v4l2_control ctrl = { .id = V4L2_CID_TEST_PATTERN };
	struct v4l2_requestbuffers rb = { 0 };
	void *mem[NBUF_MAX];
	size_t len[NBUF_MAX];
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	struct timespec t0, t1;
	uint64_t last_ts = 0;
	unsigned int errors = 0, last_seq = 0;

	while ((opt = getopt(argc, argv, "f:w:h:p:n:b:o:d:s:")) != -1) {
		switch (opt) {
		case 'f': fmtname = optarg; break;
		case 'w': w = atoi(optarg); break;
		case 'h': h = atoi(optarg); break;
		case 'p': pattern = atoi(optarg); break;
		case 'n': nframes = atoi(optarg); break;
		case 'b': nbuf = atoi(optarg); break;
		case 'o': out = optarg; break;
		case 'd': snprintf(vdev, sizeof(vdev), "%s", optarg); break;
		case 's': snprintf(sdev, sizeof(sdev), "%s", optarg); break;
		default: return 2;
		}
	}
	if (nbuf > NBUF_MAX)
		nbuf = NBUF_MAX;

	if (!strcmp(fmtname, "nv12")) {
		fourcc = V4L2_PIX_FMT_NV12; code = 0x2008; /* YUYV8_1X16 */
	} else if (!strcmp(fmtname, "ba81")) {
		fourcc = V4L2_PIX_FMT_SBGGR8; code = 0x3001;
	} else if (!strcmp(fmtname, "ba10")) {
		fourcc = V4L2_PIX_FMT_SBGGR10; code = 0x3007;
	} else {
		fourcc = V4L2_PIX_FMT_YUYV; code = 0x2008;
	}

	if (!vdev[0] && find_node("video4linux/video", "bl808-capture", vdev))
		return fprintf(stderr, "no bl808-capture node\n"), 1;
	if (!sdev[0] && find_node("video4linux/v4l-subdev", "bl808-csi", sdev))
		return fprintf(stderr, "no bl808-csi subdev\n"), 1;
	printf("video %s subdev %s\n", vdev, sdev);

	sfd = open(sdev, O_RDWR);
	if (sfd < 0)
		die(sdev);
	ctrl.value = pattern;
	if (ioctl(sfd, VIDIOC_S_CTRL, &ctrl))
		die("S_CTRL pattern");
	sf.pad = 0;
	sf.format.code = code;
	sf.format.width = w;
	sf.format.height = h;
	sf.format.field = V4L2_FIELD_NONE;
	if (ioctl(sfd, VIDIOC_SUBDEV_S_FMT, &sf))
		die("SUBDEV_S_FMT");
	printf("subdev %ux%u code %#x\n", sf.format.width, sf.format.height,
	       sf.format.code);

	vfd = open(vdev, O_RDWR);
	if (vfd < 0)
		die(vdev);
	fmt.fmt.pix.width = sf.format.width;
	fmt.fmt.pix.height = sf.format.height;
	fmt.fmt.pix.pixelformat = fourcc;
	if (ioctl(vfd, VIDIOC_S_FMT, &fmt))
		die("S_FMT");
	printf("video %ux%u %.4s bpl %u size %u\n", fmt.fmt.pix.width,
	       fmt.fmt.pix.height, (char *)&fmt.fmt.pix.pixelformat,
	       fmt.fmt.pix.bytesperline, fmt.fmt.pix.sizeimage);

	rb.count = nbuf;
	rb.type = type;
	rb.memory = V4L2_MEMORY_MMAP;
	if (ioctl(vfd, VIDIOC_REQBUFS, &rb))
		die("REQBUFS");
	for (i = 0; i < rb.count; i++) {
		struct v4l2_buffer b = { .index = i, .type = type,
					 .memory = V4L2_MEMORY_MMAP };

		if (ioctl(vfd, VIDIOC_QUERYBUF, &b))
			die("QUERYBUF");
		len[i] = b.length;
		mem[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE,
			      MAP_SHARED, vfd, b.m.offset);
		if (mem[i] == MAP_FAILED)
			die("mmap");
		memset(mem[i], 0xee, b.length);	/* guard: unwritten = 0xee */
		if (ioctl(vfd, VIDIOC_QBUF, &b))
			die("QBUF");
	}

	clock_gettime(CLOCK_MONOTONIC, &t0);
	if (ioctl(vfd, VIDIOC_STREAMON, &type))
		die("STREAMON");

	for (i = 0; i < nframes; i++) {
		struct v4l2_buffer b = { .type = type,
					 .memory = V4L2_MEMORY_MMAP };
		uint64_t ts;
		uint32_t *p;
		size_t k, untouched = 0;
		fd_set fds;
		struct timeval tv = { 2, 0 };

		FD_ZERO(&fds);
		FD_SET(vfd, &fds);
		if (select(vfd + 1, &fds, NULL, NULL, &tv) <= 0) {
			printf("frame %u: timeout\n", i);
			errors++;
			break;
		}
		if (ioctl(vfd, VIDIOC_DQBUF, &b))
			die("DQBUF");
		ts = b.timestamp.tv_sec * 1000000ULL + b.timestamp.tv_usec;
		p = mem[b.index];
		for (k = 0; k < b.bytesused / 4; k++)
			if (p[k] == 0xeeeeeeee)
				untouched++;
		printf("frame %u: buf %u seq %u%s dt %llu us flags %#x  %08x %08x %08x %08x .. last %08x  untouched words %zu\n",
		       i, b.index, b.sequence,
		       i && b.sequence != last_seq + 1 ? " (gap)" : "",
		       last_ts ? (unsigned long long)(ts - last_ts) : 0ULL,
		       b.flags, p[0], p[1], p[2], p[3],
		       p[b.bytesused / 4 - 1], untouched);
		if (b.flags & V4L2_BUF_FLAG_ERROR)
			errors++;
		last_ts = ts;
		last_seq = b.sequence;
		if (out && i == nframes - 1) {
			FILE *f = fopen(out, "wb");

			if (f) {
				fwrite(p, 1, b.bytesused, f);
				fclose(f);
			}
		}
		memset(p, 0xee, len[b.index]);
		if (ioctl(vfd, VIDIOC_QBUF, &b))
			die("QBUF");
	}

	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (ioctl(vfd, VIDIOC_STREAMOFF, &type))
		die("STREAMOFF");
	printf("%u frames in %.3f s, %u errors\n", nframes,
	       (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9,
	       errors);

	return errors ? 1 : 0;
}
