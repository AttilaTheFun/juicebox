# reassoc.swift's sums (fit.swift <dir> reassoc.spec reassoc.): inputs TL BL TR BR R L D U = v0..v7
sobel 0: 2*v4 v2 v3 -2*v5 -v0 -v1
sobel 1: 2*v6 v1 v3 -2*v7 -v0 -v2
sub_of_sums 0: v0 v1 v2 -v3 -v4 -v5
left_chain 0: v0 v1 v2 v3 v4
right_chain 0: v0 v1 v2 v3 v4
pairs 0: v0 v1 v2 v3
a_minus_sum 0: v0 -v1 -v2
sum_minus_a 0: v0 v1 -v2
sum_minus_sum 0: v0 v1 -v2 -v3
three 0: v0 v1 v2
three 1: v0 v1 v2
