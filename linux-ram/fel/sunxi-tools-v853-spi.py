"""Let sunxi-fel (github.com/linux-sunxi/sunxi-tools) read and write the dongle's flash: run in its source folder, then `make sunxi-fel`."""
s = open("soc_info.c").read()
assert "A523_SPI_BASE" in s and "0x1886" in s
i = s.index("0x1886"); j = s.index(".flags", i); at = s.rfind("\n", 0, j) + 1
assert ".spi_base" not in s[i:j], "already there"
open("soc_info.c", "w").write(s[:at] + "\t\t.spi_base     = A523_SPI_BASE,\n\t\t.spi_pins     = SPI_PINS(0, 1, 2, 3),\n\t\t.spi_pinmux   = SUN50I_GPC_SPI0,\n" + s[at:])
