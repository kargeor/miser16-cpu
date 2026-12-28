// Yosys techmap templates for area.ys. The portable CPU needs neither module.

// Put conditional inversion on the carry chain's B input. Use the final
// carry directly, so the mapper needs no XOR bank or extra carry-out LUT.
(* techmap_celltype = "miser16_add" *)
module xo2_add (
  input  wire [15:0] second,
  input  wire [15:0] top,
  input  wire        subtract,
  input  wire        carry_in,
  output wire [15:0] sum,
  output wire        carry_out
);
  wire [15:0] carries, propagate;
  \$alu #(
    .A_WIDTH (16),
    .B_WIDTH (16),
    .Y_WIDTH (16),
    .A_SIGNED(0),
    .B_SIGNED(0)
  ) arithmetic (
    .A (second),
    .B (top),
    .BI(subtract),
    .CI(carry_in),
    .Y (sum),
    .CO(carries),
    .X (propagate)
  );
  assign carry_out = carries[15];
endmodule

// Both inputs of this selector are four-input functions. Join the LUTs
// with their slice's built-in mux. A, B, S and Y are Yosys $mux port names.
(* techmap_celltype = "$mux" *)
module xo2_logic_select #(
  parameter WIDTH = 1
) (
  input  wire A,
  input  wire B,
  input  wire S,
  output wire Y
);
  wire _TECHMAP_FAIL_ = WIDTH != 1;
  PFUMX _TECHMAP_REPLACE_ (
    .ALUT(B),
    .BLUT(A),
    .C0  (S),
    .Z   (Y)
  );
endmodule
