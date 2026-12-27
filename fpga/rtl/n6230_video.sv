// SPDX-License-Identifier: GPL-3.0-or-later
// The analog output, for a CRT TV: the phone's 128 x 128 screen from block RAM in the middle of a 15.6 kHz raster,
// 240 lines at 59.6 Hz (NTSC) or 288 at 50.1 Hz (PAL). Its size is 1x or larger: 2x on PAL, 1.65x on NTSC, both 88 % of
// the height, which a TV's edge doesn't cut. At 1.65x 32 rows become 53 lines: a line that covers parts of two rows
// mixes them by those parts, so every row gets the same light. Across, a phone pixel only lasts longer: the whole
// number of ce_pix that comes closest to square. HDMI does not come from here (6230.sv).
//
// The output changes only with ce_pix: the analog converter shows every clock.
module n6230_video
(
	input             clk,                  // 50 MHz
	input             reset,

	input             pal, zoom,            // taken over between two frames
	output            frame_start,          // the raster is past the picture

	input             wr_en,                // n6230_ddr: four RGB565 pixels a beat, the first in the low bits
	input      [11:0] wr_addr,
	input      [63:0] wr_data,
	input             shown,

	output            ce_pix,
	output reg        hs,
	output reg        vs,
	output reg        hbl,
	output reg        vbl,
	output reg [23:0] rgb
);

localparam LCD = 128;
localparam H_ACTIVE = 1280, H_SYNC = 128, H_TOTAL = 1600;  // in ce_pix, every second clock
localparam V_FP = 4, V_SYNC = 3;
localparam LINE = 32;               // a line's height, in the units of row_h

// the first line and column of the picture and the first line after it, by system and size
reg         pal1, zoom1;
wire  [8:0] v_active = pal1 ? 9'd288 : 9'd240;
wire  [8:0] v_total  = pal1 ? 9'd312 : 9'd262;
wire [10:0] h_sync0  = pal1 ? 11'(H_ACTIVE + 48) : 11'(H_ACTIVE + 64);
wire  [6:0] row_h    = !zoom1 ? 7'd32 : pal1 ? 7'd64 : 7'd53;    // of a phone row
wire  [2:0] width    = zoom1 ? 3'd7 : pal1 ? 3'd3 : 3'd4;        // of a phone pixel, in ce_pix
wire [10:0] x0 = zoom1 ? 11'((H_ACTIVE - 7 * LCD) / 2) :
	pal1 ? 11'((H_ACTIVE - 3 * LCD) / 2) : 11'((H_ACTIVE - 4 * LCD) / 2);
wire  [8:0] y0 = !zoom1 ? (pal1 ? 9'd80 : 9'd56) : pal1 ? 9'd16 : 9'd14;
wire  [8:0] y1 = v_active - y0;

reg div;
always @(posedge clk) div <= !reset && !div;
assign ce_pix = !div;

reg [10:0] hc;
reg  [8:0] vc;
wire       line_end = hc == H_TOTAL - 1;
always @(posedge clk) begin
	if (reset) begin
		hc     <= 11'd0;
		vc     <= 9'd0;
		pal1   <= pal;
		zoom1  <= zoom;
	end else if (ce_pix) begin
		hc <= hc + 1'd1;
		if (line_end) begin
			hc <= 11'd0;
			vc <= vc + 1'd1;
			if (vc == v_total - 1'd1) begin
				vc     <= 9'd0;
				pal1   <= pal;
				zoom1  <= zoom;
			end
		end
	end
end

// the phone's column and row at hc and vc, and how much of the row is left where the line starts
reg       in_x, in_y;
reg [6:0] x, y;
reg [2:0] sub;
reg [6:0] left;
wire      row_end = left <= LINE;
always @(posedge clk) begin
	if (reset) begin
		in_x <= 1'd0;
		in_y <= 1'd0;
	end else if (ce_pix) begin
		sub <= sub + 1'd1;
		if (sub == width - 1'd1) begin
			sub <= 3'd0;
			x   <= x + 1'd1;
			if (x == 7'(LCD - 1)) in_x <= 1'd0;
		end
		if (hc == x0 - 1'd1) begin
			sub  <= 3'd0;
			x    <= 7'd0;
			in_x <= 1'd1;
		end
		if (line_end) begin
			left <= left - 7'(LINE) + (row_end ? row_h : 7'd0);
			if (row_end) y <= y + 1'd1;
			if (vc == y0 - 1'd1) begin
				left <= row_h;
				y    <= 7'd0;
				in_y <= 1'd1;
			end
			if (vc == y1 - 1'd1) in_y <= 1'd0;
		end
	end
end
wire [4:0] below = row_end ? 5'(LINE - left) : 5'd0;   // the row below's part of this line

// the copy starts right below the picture and takes a fraction of a millisecond: the next picture's first line is at
// least 50 lines away (3.2 ms)
assign frame_start = ce_pix && hc == 11'd0 && vc == y1;

reg [63:0] ram [0:4095];
always @(posedge clk) if (wr_en) ram[wr_addr] <= wr_data;

// Between two ce_pix the pixel's row is read, then the row below it. One stage to the next with ce_pix: the place, the
// two words, the pixel.
reg [11:0] raddr;
reg [63:0] q, q_row;
always @(posedge clk) begin
	raddr <= {ce_pix ? y + 7'd1 : y, x[6:2]};
	q     <= ram[raddr];
	q_row <= q;
end

function [23:0] rgb888(input [15:0] c);
	rgb888 = {c[15:11], c[15:13], c[10:5], c[10:9], c[4:0], c[4:2]};
endfunction
function [7:0] mix(input [7:0] a, b, input [4:0] part);
	mix = 8'((14'(a) * (14'(LINE) - part) + 14'(b) * part + 14'(LINE / 2)) / LINE);
endfunction

reg         in1, hs1, vs1, hbl1, vbl1;
reg   [1:0] rsel;
wire [23:0] a = rgb888(q_row[16 * rsel +: 16]), b = rgb888(q[16 * rsel +: 16]);
always @(posedge clk) if (ce_pix) begin
	rsel  <= x[1:0];
	in1   <= in_x && in_y;
	hbl1  <= hc >= H_ACTIVE;
	vbl1  <= vc >= v_active;
	hs1   <= hc >= h_sync0 && hc < h_sync0 + H_SYNC;
	vs1   <= vc >= v_active + V_FP && vc < v_active + V_FP + V_SYNC;

	hs    <= hs1;
	vs    <= vs1;
	hbl   <= hbl1;
	vbl   <= vbl1;
	rgb   <= in1 && shown ?
	         {mix(a[23:16], b[23:16], below), mix(a[15:8], b[15:8], below), mix(a[7:0], b[7:0], below)} : 24'd0;
end

endmodule
