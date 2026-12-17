/* ext2/ext3 読み取り専用(定常ブートで sys1 の /boot を読むため)。
 *
 * - 対応: ブロックサイズ 1K/2K/4K、直接+1重+2重間接ブロック、
 *   通常ファイルとディレクトリ。extents(ext4)形式は扱わない
 *   (sys1 は ext3 で確定。docs/32 §1)
 * - ジャーナルは再生しない(読み取りのみ。前回正常マウント前提で、
 *   不整合時はファイルが見つからない=取得失敗として扱う)
 * - 読み出しは SATA バウンス経由のブロック単位コピー
 */
#include "soc.h"

#define K1(x)		(((u32)(x) & 0x1fffffffu) | 0xa0000000u)
int xcl_sata_read(u32 lba_lo, u32 lba_hi, u32 count, u32 dst_phys);

#define BLKBUF_PHYS	0x1e340000u	/* 4KB ブロック用作業バッファ */
#define INDBUF_PHYS	0x1e341000u	/* 間接ブロック用 */

static u32 part_lba;		/* 対象パーティションの開始 LBA */
static u32 blk_size;		/* 1024/2048/4096 */
static u32 inodes_per_group;
static u32 inode_size;
static u32 groups;		/* ブロックグループ数 */

static u16 le16(const u8 *p) { return p[0] | ((u16)p[1] << 8); }
static u32 le32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static int read_bytes(u32 off_lo, u32 off_hi, u32 len, u32 dst_phys)
{
	/* パーティション内バイトオフセット→LBA 変換して読む(ブロック境界前提で使う) */
	u32 lba = part_lba + off_lo / 512;
	(void)off_hi;
	return xcl_sata_read(lba, 0, len / 512, dst_phys);
}

static int read_block(u32 blk, u32 dst_phys)
{
	u32 off = blk * blk_size;
	return read_bytes(off, 0, blk_size, dst_phys);
}

/* MBR からパーティション index(0起算)の開始 LBA を得る */
int xcl_part_lba(int index, u32 *out)
{
	if (xcl_sata_read(0, 0, 1, BLKBUF_PHYS) != 0)
		return -1;
	{
		const u8 *mbr = (const u8 *)K1(BLKBUF_PHYS);
		const u8 *e;
		if (mbr[510] != 0x55 || mbr[511] != 0xaa)
			return -1;
		e = mbr + 0x1be + index * 16;
		if (e[4] == 0)
			return -1;
		*out = le32(e + 8);
		return 0;
	}
}

/* スーパーブロックを読んで FS パラメータを確定する */
int xcl_ext3_mount(u32 partition_lba)
{
	const u8 *sb;
	part_lba = partition_lba;
	if (xcl_sata_read(part_lba + 2, 0, 2, BLKBUF_PHYS) != 0)	/* +1024B */
		return -1;
	sb = (const u8 *)K1(BLKBUF_PHYS);
	if (le16(sb + 56) != 0xef53)
		return -1;
	blk_size = 1024u << le32(sb + 24);
	if (blk_size != 1024 && blk_size != 2048 && blk_size != 4096)
		return -1;
	inodes_per_group = le32(sb + 40);
	inode_size = le16(sb + 88);
	if (inode_size < 128)
		inode_size = 128;
	{
		u32 blocks = le32(sb + 4);
		u32 per = le32(sb + 32);	/* s_blocks_per_group */
		if (!per)
			return -1;
		groups = (blocks + per - 1) / per;
	}
	return 0;
}

struct xinode {
	u16 mode;
	u32 size;
	u32 blocks[15];
	u32 flags;
};

static int read_inode(u32 ino, struct xinode *out)
{
	u32 group = (ino - 1) / inodes_per_group;
	u32 index = (ino - 1) % inodes_per_group;
	u32 gdblk = (blk_size == 1024) ? 2 : 1;
	const u8 *gd;
	u32 itable, off;
	/* グループディスクリプタ(32B)は gdblk の先頭から group 番目。
	 * 4KB ブロックなら1ブロックに収まる範囲だけ扱う(グループ数<=128) */
	if (read_block(gdblk, BLKBUF_PHYS) != 0)
		return -1;
	gd = (const u8 *)K1(BLKBUF_PHYS) + group * 32;
	itable = le32(gd + 8);
	off = itable * blk_size + index * inode_size;
	if (read_bytes(off, 0, 512, INDBUF_PHYS) != 0)
		return -1;
	{
		const u8 *ip = (const u8 *)K1(INDBUF_PHYS) + (off % 512);
		int i;
		out->mode = le16(ip + 0);
		out->size = le32(ip + 4);
		out->flags = le32(ip + 32);
		for (i = 0; i < 15; i++)
			out->blocks[i] = le32(ip + 40 + i * 4);
	}
	return 0;
}

/* 論理ブロック番号→物理ブロック番号(直接/1重/2重)。0=穴 */
static u32 map_block(const struct xinode *ino, u32 logical)
{
	u32 per = blk_size / 4;
	const u8 *ib;
	if (logical < 12)
		return ino->blocks[logical];
	logical -= 12;
	if (logical < per) {
		if (!ino->blocks[12])
			return 0;
		if (read_block(ino->blocks[12], INDBUF_PHYS) != 0)
			return 0;
		ib = (const u8 *)K1(INDBUF_PHYS);
		return le32(ib + logical * 4);
	}
	logical -= per;
	if (logical < per * per) {
		u32 l1 = logical / per, l2 = logical % per;
		u32 b;
		if (!ino->blocks[13])
			return 0;
		if (read_block(ino->blocks[13], INDBUF_PHYS) != 0)
			return 0;
		ib = (const u8 *)K1(INDBUF_PHYS);
		b = le32(ib + l1 * 4);
		if (!b)
			return 0;
		if (read_block(b, INDBUF_PHYS) != 0)
			return 0;
		ib = (const u8 *)K1(INDBUF_PHYS);
		return le32(ib + l2 * 4);
	}
	return 0;	/* 3重間接は扱わない(6MB級ファイルでは到達しない) */
}

/* ファイル全ブロックを dst へ順に書く。*out_size に i_size */
static int read_file_data(const struct xinode *ino, u32 dst_phys, u32 *out_size)
{
	u32 nblk = (ino->size + blk_size - 1) / blk_size;
	u32 i;
	for (i = 0; i < nblk; i++) {
		u32 phys = map_block(ino, i);
		if (!phys)
			return -1;
		if (read_block(phys, dst_phys + i * blk_size) != 0)
			return -1;
	}
	*out_size = ino->size;
	return 0;
}

/* ディレクトリ内から名前を探し inode 番号を返す(0=なし) */
static u32 dir_lookup(const struct xinode *dir, const char *name, u32 namelen)
{
	u32 nblk = (dir->size + blk_size - 1) / blk_size;
	u32 i;
	for (i = 0; i < nblk; i++) {
		u32 phys = map_block(dir, i);
		const u8 *b, *end;
		if (!phys)
			continue;
		if (read_block(phys, BLKBUF_PHYS) != 0)
			return 0;
		b = (const u8 *)K1(BLKBUF_PHYS);
		end = b + blk_size;
		while (b + 8 <= end) {
			u32 eino = le32(b);
			u16 reclen = le16(b + 4);
			u8 nlen = b[6];
			if (reclen < 8)
				break;
			if (eino && nlen == namelen) {
				u32 j;
				for (j = 0; j < namelen; j++)
					if (b[8 + j] != (u8)name[j])
						break;
				if (j == namelen)
					return eino;
			}
			b += reclen;
		}
	}
	return 0;
}

/* パス("/boot/vmlinux.bin" 形式)を解決して inode を得る */
static int resolve(const char *path, struct xinode *out)
{
	u32 ino = 2;	/* ルート */
	const char *p = path;
	while (*p) {
		const char *start;
		u32 len, next;
		struct xinode dir;
		while (*p == '/')
			p++;
		if (!*p)
			break;
		start = p;
		while (*p && *p != '/')
			p++;
		len = p - start;
		if (read_inode(ino, &dir) != 0)
			return -1;
		if ((dir.mode & 0xf000) != 0x4000)
			return -1;
		next = dir_lookup(&dir, start, len);
		if (!next)
			return -1;
		ino = next;
	}
	return read_inode(ino, out);
}

int xcl_ext3_read_file(const char *path, u32 dst_phys, u32 *out_size)
{
	struct xinode ino;
	if (resolve(path, &ino) != 0)
		return -1;
	if ((ino.mode & 0xf000) != 0x8000)
		return -1;
	if (ino.flags & 0x80000)	/* extents 形式は未対応 */
		return -1;
	return read_file_data(&ino, dst_phys, out_size);
}

int xcl_ext3_file_size(const char *path, u32 *out_size)
{
	struct xinode ino;
	if (resolve(path, &ino) != 0)
		return -1;
	*out_size = ino.size;
	return 0;
}
