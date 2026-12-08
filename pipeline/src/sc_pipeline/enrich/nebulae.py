"""Nebulae: nearby showpieces as image cards at their real place, size and brightness.

Each nebula is an image (an ESO or NOIRLab observatory image for the bright showpieces, whose
cores the sky surveys saturate; else a DSS2 colour cutout from CDS's hips2fits), placed at its distance and facing the Sun: exactly
right from near Earth, and faded by the engine as the view moves away from Earth's line of sight.

Per image:
  stars removed: every Gaia DR3 star in the field masked (radius by magnitude), with the small
                 points Gaia's list misses found by a median filter, and the holes filled from
                 their surroundings (push-pull: a weighted image pyramid);
  background:    the sky level along the border subtracted, and the edges faded to zero, so the
                 card holds the nebula alone (the dome holds the sky behind it);
  brightness:    scaled so the card's total light is the nebula's integrated V magnitude, in the
                 dome's surface-brightness units (sky.MAG_ZERO).

The Magellanic Clouds (GALAXIES) are cards too, at their distance, but a galaxy is made of stars:
  image:         a DSS2 colour mosaic from hips2fits, cut in tiles on one gnomonic grid (exact
                 astrometry, so no fit);
  stars removed: only those the engine draws as points (the catalogue's and Gaia's, to the sky
                 dome's cut); every fainter star stays, as the galaxy's own light;
  brightness:    the light the sky dome holds for the galaxy (its glow above the Milky Way's level
                 around it, under the card's window), so the card replaces it exactly: the sky
                 stage then lowers the dome under the card to that surrounding level.

Writes nebulae.tsv and textures/neb_<id>.png (spec in docs/data-format.md). Downloads are cached
in data/raw/nebulae/.
"""

import io
import math
import re
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import pandas as pd
from PIL import Image, ImageFilter

from . import net, sky

HIPS2FITS = "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"
# Observatory image archives (both run the same publishing software, so their pages read alike).
ARCHIVES = {"eso": ("https://www.eso.org/public/images/{id}/", "ESO"),
            "noirlab": ("https://noirlab.edu/public/images/{id}/", "NOIRLab")}
DSS_CREDIT = "DSS2 colour (STScI Digitized Sky Survey; CDS hips2fits)"
DSS_LICENCE = "Digitized Sky Surveys: STScI, under U.S. Government grant NAG W-2166; non-commercial use with credit"
OBSERVATORY_LICENCE = "CC BY 4.0"
MAX_SIZE = 2048  # texture's longest side, pixels
ATTRIBUTION = ("Nebula images: ESO and NOIRLab (CC BY 4.0; credits per image in nebulae.tsv) and the Digitized Sky "
               "Surveys (STScI, via CDS hips2fits; also the Magellanic Clouds). Positions and planetary-nebula "
               "parallaxes: SIMBAD. Magellanic Cloud distances: Pietrzynski et al. 2019, Graczyk et al. 2020.")


@dataclass(frozen=True)
class Nebula:
    id: str
    name: str
    simbad: str               # SIMBAD identifier: position, size, type
    aliases: str              # also found by search (comma-separated)
    vmag: float = 0.0         # integrated V magnitude (catalogued; approximate) of an observatory
                              # image; 0: its light is taken from the card it lies in
    image: str = ""           # "eso:<id>" or "noirlab:<id>"; "dss" or "halpha": a survey mosaic,
                              # its light fitted to the sky dome's hydrogen glow; "": no image (a
                              # dark cloud: a name, a place and a description)
    card_deg: float = 0.0     # survey mosaics and dark clouds: the card's width and height
    size_px: int = 0          # survey mosaics: the image's width and height
    center: tuple = ()        # (ra, dec) the card is centred on, if not SIMBAD's position
    kind: str = ""            # its type, if not SIMBAD's
    galaxy: bool = False      # in another galaxy (out of reach: the scope is pointed at it)
    dist_simbad: str = ""     # SIMBAD object whose parallax gives the distance (default: simbad)
    dist_pc: float = 0.0      # else a fixed distance...
    dist_ref: str = ""        # ...and its source
    description: str = ""     # a few sentences about the object, shown in the engine's panel
    max_boost: float = 0.0    # the most the view held on it may be stretched (0: no limit of its own);
                              # for a faint card beside much brighter glow, which would burn out


@dataclass(frozen=True)
class Galaxy:
    id: str
    name: str
    simbad: str               # SIMBAD identifier: centre
    aliases: str
    card_deg: float           # the card's width and height (its window shows fully within 3/4 of it)
    size_px: int              # the image's width and height
    dist_pc: float
    dist_ref: str
    description: str
    kind: str = "galaxy (satellite of the Milky Way)"
    vmag: float = 0.0         # total V, for a galaxy Gaia does not resolve (its light is not in
                              # the dome's star counts); 0: the light the dome holds for it


GALAXIES = [
    Galaxy("lmc", "Large Magellanic Cloud", "NAME LMC", "LMC,Nubecula Major", 14.0, 8192, 49590.0,
           "Pietrzyński et al. 2019 (Nature 567, 200), eclipsing binaries",
           "The largest of the Milky Way's satellite galaxies, about 50,000 parsecs away and some 10% of our "
           "Galaxy's mass, plain to the eye from the southern hemisphere. A barred spiral disrupted into an "
           "irregular shape by the Milky Way's and the Small Cloud's pull. It is rich in gas and forming "
           "stars: its Tarantula Nebula is the most active star-forming region in the Local Group, and in "
           "1987 it held the nearest supernova seen since the telescope was invented."),
    Galaxy("smc", "Small Magellanic Cloud", "NAME SMC", "SMC,Nubecula Minor", 7.0, 4096, 62440.0,
           "Graczyk et al. 2020 (ApJ 904, 13), eclipsing binaries",
           "A dwarf irregular galaxy about 62,000 parsecs away, the Large Cloud's smaller companion. The two "
           "trail a stream of hydrogen, the Magellanic Stream, torn out as they fall around the Milky Way, and "
           "a bridge of gas and young stars joins them. Poor in heavy elements, it shows how stars form in "
           "conditions like the early universe's. It is seen nearly end-on: it is stretched some 20,000 "
           "parsecs along our line of sight."),
    Galaxy("m31", "Andromeda Galaxy", "M  31", "M31,NGC 224,Andromeda", 4.5, 4096, 761000.0,
           "Li et al. 2021 (ApJ 920, 84), Cepheids",
           "The nearest large galaxy, a spiral like the Milky Way but somewhat bigger, with perhaps a trillion "
           "stars. At about 760,000 parsecs it is the farthest thing most people can see with the naked eye, a "
           "faint smudge in a dark sky; its light left it 2.5 million years ago. It is falling toward us at "
           "about 110 km/s, and in some four or five billion years the two galaxies will merge. Its two bright "
           "companions, M32 and M110, sit just off its disc.",
           kind="spiral galaxy (Local Group)", vmag=3.44),  # V_T, RC3
    Galaxy("m33", "Triangulum Galaxy", "M  33", "M33,NGC 598,Triangulum", 1.6, 2048, 840000.0,
           "Breuval et al. 2023 (ApJ 951, 118), Cepheids",
           "The third-largest galaxy of the Local Group, after Andromeda and the Milky Way: a loose spiral "
           "about a tenth of the Milky Way's mass, seen nearly face-on some 840,000 parsecs away. It is "
           "forming stars briskly; its giant H II region NGC 604 is among the largest known, some 400 parsecs "
           "across. It may be a satellite of Andromeda. In a very dark sky it is a naked-eye object, the most "
           "distant one some people can see.",
           kind="spiral galaxy (Local Group)", vmag=5.72),  # V_T, RC3
]
TILE = 2048  # hips2fits cutout size for the mosaics


NEBULAE = [
    Nebula("m42", "Orion Nebula", "M 42", "M42,NGC 1976", 4.0, image="eso:eso1723a",
           dist_simbad="NAME Orion Nebula Cluster",
           description="The nearest large stellar nursery, the fuzzy middle 'star' of Orion's sword. Its gas "
                       "is lit by the Trapezium, a knot of hot young stars at its heart; the hottest, θ¹ "
                       "Orionis C, is some 30 times the Sun's mass. Its cluster's stars are only one to "
                       "three million years old, and Hubble found discs of planet-forming material around "
                       "many of them. It is a blister on the face of a much larger dark molecular cloud."),
    Nebula("m8", "Lagoon Nebula", "M 8", "M8,NGC 6523", 6.0, image="eso:eso1403a", dist_simbad="NGC 6530",
           description="A large star-forming cloud in Sagittarius, seen against the bright star fields toward "
                       "the centre of the Galaxy and visible to the naked eye from dark sites. A dark lane of "
                       "dust across it gives it its name. The young cluster NGC 6530 sits in it, and its "
                       "brightest knot, the Hourglass, is lit by the massive young star Herschel 36. The red "
                       "is hydrogen glowing under the stars' ultraviolet light."),
    Nebula("ngc7293", "Helix Nebula", "NGC 7293", "NGC 7293", 7.6, image="eso:eso0907a",
           description="One of the nearest planetary nebulae: the outer layers of a dying Sun-like star, cast "
                       "off over the last ten thousand years or so and lit by the star's exposed core, now a "
                       "white dwarf of about 100,000 K. The blue-green inside is oxygen, the red rim hydrogen "
                       "and nitrogen. Its inner edge holds thousands of comet-like knots of gas, each about the "
                       "size of the Solar System. The Sun will end the same way in about five billion years."),
    Nebula("m57", "Ring Nebula", "M 57", "M57,NGC 6720", 8.8, image="noirlab:noao-m57largeblock",
           description="A planetary nebula in Lyra: gas thrown off by a dying star, now a white dwarf at its "
                       "centre, over the last few thousand years. The ring is most likely a barrel-shaped "
                       "shell seen nearly end-on, so we look through its open ends. Its colours sort the gas by "
                       "how hard it is ionised: oxygen glows green-blue near the hot star, hydrogen and nitrogen "
                       "red farther out."),
    Nebula("m27", "Dumbbell Nebula", "M 27", "M27,NGC 6853", 7.5, image="noirlab:noao-m27-kpno-mayall-4-m",
           description="The first planetary nebula ever found, by Charles Messier in 1764, and one of the "
                       "brightest. A dying star's outer layers are expanding from it, lit by its hot core, now "
                       "a white dwarf. Its bright 'apple core' is the dense waist of an hourglass-shaped shell "
                       "seen from the side; the fainter red wings around it fill out the rest. It is thought to "
                       "be some ten thousand years old."),
    Nebula("m1", "Crab Nebula", "M 1", "M1,NGC 1952", 8.4, image="noirlab:iotw2311a",
           dist_pc=2000.0, dist_ref="Trimble 1973 (PASP 85, 579)",
           description="The wreck of a star that exploded as a supernova seen from Earth in 1054, bright enough "
                       "to see by day for weeks, as Chinese astronomers recorded. At its centre a pulsar, a "
                       "neutron star some 20 km across spinning 30 times a second, powers the bluish glow of "
                       "electrons spiralling in magnetic fields. The red-orange filaments are the star's "
                       "debris, still flying outward at about 1,500 km/s."),

    # Observatory images.
    Nebula("carina", "Carina Nebula", "NAME Carina Nebula", "NGC 3372,Eta Carinae Nebula", 1.0, image="eso:eso1250a",
           dist_simbad="Cl Trumpler 16",
           description="One of the largest and brightest nebulae in the sky, four times the size of the Orion "
                       "Nebula, in the southern Milky Way. Its clusters hold some of the most massive stars known, "
                       "among them Eta Carinae, which flared to become the second-brightest star in the sky in the "
                       "1840s and will one day explode. Their light and winds are carving the surrounding cloud "
                       "into pillars and dark globules."),
    Nebula("tarantula", "Tarantula Nebula", "NAME Tarantula Nebula", "30 Doradus,NGC 2070", image="eso:eso0650a",
           galaxy=True, kind="emission nebula (H II region) in the Large Magellanic Cloud",
           dist_pc=49590.0, dist_ref="the Large Magellanic Cloud's, Pietrzyński et al. 2019 (Nature 567, 200)",
           description="The most active star-forming region in the Local Group, in the Large Magellanic Cloud. "
                       "Were it as near as the Orion Nebula it would cast shadows. At its heart the cluster R136 "
                       "holds the most massive stars known, some over 200 times the Sun's mass. Supernova 1987A, "
                       "the nearest seen since the telescope, went off at its edge."),
    Nebula("m16", "Eagle Nebula", "M  16", "M16,NGC 6611,IC 4703", 6.0, image="eso:eso0926a",
           description="A young cluster and the cloud it was born from, in Serpens. Its dark columns of gas and "
                       "dust, each light-years long, became famous as Hubble's 'Pillars of Creation'; new stars are "
                       "forming in their tips as the cluster's hot stars evaporate them."),
    Nebula("m17", "Omega Nebula", "M  17", "M17,NGC 6618,Swan Nebula", 6.0, image="eso:eso0925a",
           description="Also called the Swan Nebula: one of the brightest and most massive star-forming regions in "
                       "the Galaxy, in Sagittarius. A cluster of young, hot stars hidden in its dust lights the gas, "
                       "and there is enough of it left to make many more."),
    Nebula("m20", "Trifid Nebula", "M  20", "M20,NGC 6514", 6.3, image="eso:eso0930a",
           description="Three kinds of nebula in one, in Sagittarius: red glowing hydrogen around a young multiple "
                       "star, split into three lobes by dark lanes of dust, and a blue reflection nebula to the "
                       "north, where dust scatters a star's light."),
    Nebula("rosette", "Rosette Nebula", "NAME Rosette Nebula", "NGC 2237,NGC 2238,NGC 2239,NGC 2246", 0.0,
           image="noirlab:noao-rosette_mulligan", dist_simbad="NGC 2244",
           description="A great wreath of glowing hydrogen in Monoceros, some 40 parsecs across. The young cluster "
                       "NGC 2244 at its centre has blown a hole in the cloud with its winds and radiation; its "
                       "edges are still dense enough to form stars."),
    Nebula("horsehead", "Horsehead Nebula", "NAME Horsehead Nebula", "Barnard 33", image="eso:eso0202a",
           kind="dark nebula", dist_pc=387.5, dist_ref="that of sigma Orionis, Schaefer et al. 2016 (AJ 152, 213)",
           description="A pillar of cold dust and gas in Orion, in the shape of a horse's head, seen in silhouette "
                       "against the glowing hydrogen of IC 434 behind it. It is part of the Orion B molecular "
                       "cloud, lit by the bright star sigma Orionis, and is slowly being eroded by its light."),

    # Survey mosaics: DSS2 colour, or SHASSA's hydrogen-alpha for the largest.
    Nebula("flame", "Flame Nebula", "NAME Flame Nebula", "NGC 2024", image="dss", card_deg=1.2, size_px=2048,
           center=(85.33, -2.18), kind="emission nebula (H II region)",
           dist_pc=423.0, dist_ref="Kounkel et al. 2017 (ApJ 834, 142), VLBA parallaxes",
           description="A bright star-forming region beside Alnitak, the eastern star of Orion's belt, with a dark "
                       "lane of dust running through it like the burnt wick of a flame. The young cluster inside "
                       "it is hidden by the dust; infrared images show hundreds of stars under a million years "
                       "old."),
    Nebula("ngc7000", "North America Nebula", "NAME North America Nebula", "NGC 7000", image="dss", card_deg=3.0,
           size_px=4096, kind="emission nebula (H II region)",
           dist_pc=809.0, dist_ref="Zucker et al. 2020 (A&A 633, A51), dust distance",
           description="A large cloud of glowing hydrogen in Cygnus, near Deneb, its shape outlined by dark dust "
                       "like the continent's. With the Pelican Nebula it is one region; a dark cloud in front, "
                       "LDN 935, divides them. It is lit by young, hot stars hidden behind the dust."),
    Nebula("ic5070", "Pelican Nebula", "NAME Pelican Nebula", "IC 5070,IC 5067", image="dss", card_deg=1.5,
           size_px=2048, kind="emission nebula (H II region)",
           dist_pc=809.0, dist_ref="that of the North America Nebula, Zucker et al. 2020 (A&A 633, A51)",
           description="The western part of the North America Nebula's region, across a dark cloud from it, in the "
                       "shape of a pelican's head. Its bright ionization front is slowly eating into the cold "
                       "cloud, and young stars and jets are emerging from it."),
    Nebula("ic1805", "Heart Nebula", "NAME Heart Nebula", "IC 1805,Sharpless 190", image="dss", card_deg=3.0,
           size_px=4096, kind="emission nebula (H II region)", dist_simbad="IC 1805",
           description="A large emission nebula in Cassiopeia, shaped like a heart, lit by the young cluster at its "
                       "centre, Melotte 15, whose stars include some of 50 times the Sun's mass. With the Soul "
                       "Nebula beside it, it is part of a great star-forming complex in the Perseus Arm."),
    Nebula("ic1848", "Soul Nebula", "IC 1848", "Westerhout 5,Sharpless 199,Embryo Nebula", image="dss",
           card_deg=3.0, size_px=4096, kind="emission nebula (H II region)",
           description="The Heart Nebula's neighbour in Cassiopeia, lit by the young cluster IC 1848. The pressure "
                       "of its hot stars' light is driving new star formation in the dense rims and pillars "
                       "around its cavities."),
    Nebula("ngc1499", "California Nebula", "NAME California Nebula", "NGC 1499", image="dss", card_deg=3.2,
           size_px=4096, kind="emission nebula (H II region)", dist_simbad="* ksi Per",
           description="A long, faint band of glowing hydrogen in Perseus, the shape of the state of California, "
                       "some 30 parsecs long. It is lit by a single star, xi Persei, one of the hottest in the "
                       "sky, running away from the cluster it was born in."),
    Nebula("ic1318", "Gamma Cygni Nebula", "IC 1318", "IC 1318,Sharpless 108,Butterfly Nebula", image="dss",
           card_deg=5.0, size_px=4096, center=(305.56, 40.26), kind="emission nebula (H II region)",
           dist_pc=1500.0, dist_ref="approximate: the Cygnus X region, 1.3 to 1.7 kpc (Rygl et al. 2012, A&A 539, A79)",
           description="A large, patchy region of glowing hydrogen around Sadr, gamma Cygni, the star at the "
                       "centre of the Northern Cross; the star itself is in front, unrelated. It is part of the "
                       "Cygnus X complex, one of the richest star-forming regions in the Galaxy, crossed by dark "
                       "lanes of dust."),
    Nebula("cygloop", "Cygnus Loop", "NAME Cygnus Loop", "Veil Nebula,NGC 6960,NGC 6992,NGC 6995",
           image="dss", card_deg=4.0, size_px=4096, kind="supernova remnant", max_boost=30.0,
           dist_pc=725.0, dist_ref="Fesen et al. 2021 (arXiv:2109.05368), Gaia EDR3",
           description="The expanding shell of a star that exploded some 10,000 to 20,000 years ago, now about 40 "
                       "parsecs across. Where its shock wave hits the surrounding gas it glows in thin, twisted "
                       "filaments, the Veil Nebula: red hydrogen and blue-green oxygen."),
    Nebula("rhooph", "Rho Ophiuchi Clouds", "NAME rho Oph Dark Cloud", "rho Ophiuchi,IC 4604", image="dss",
           card_deg=5.0, size_px=4096, center=(247.0, -24.5), kind="molecular cloud and reflection nebulae",
           dist_pc=139.0, dist_ref="Zucker et al. 2020 (A&A 633, A51), dust distance",
           description="One of the nearest star-forming clouds, beside Antares: dark dust lanes streaming from a "
                       "cloud lit in many colours: blue where dust reflects the light of rho Ophiuchi, yellow-red "
                       "around Antares, red where hydrogen glows. Hundreds of young stars are forming in its dense "
                       "core."),
    Nebula("barnard", "Barnard's Loop", "NAME Barnard's Loop", "Sharpless 276", image="halpha", card_deg=15.0,
           size_px=2048, center=(84.0, -3.0), kind="emission nebula (H II region)",
           dist_pc=400.0, dist_ref="approximate: the Orion complex (Zucker et al. 2020, A&A 633, A51)",
           description="A huge arc of faint glowing hydrogen around Orion's belt and sword, some 100 parsecs "
                       "across, too faint to see by eye. It is thought to be a shell blown by the winds and "
                       "supernovae of the Orion OB1 association's massive stars over a few million years."),
    Nebula("lambdaori", "Lambda Orionis Ring", "SH  2-264", "Sharpless 264,Meissa Ring,Angelfish Nebula",
           image="halpha", card_deg=6.5, size_px=2048, center=(83.8, 9.9), kind="emission nebula (H II region)",
           dist_simbad="Cl Collinder 69",
           description="A ring of glowing gas and dust some 50 parsecs across around lambda Orionis (Meissa), the "
                       "star at Orion's head. A supernova a million years ago probably cleared its centre; the "
                       "hot stars of the cluster Collinder 69 light the gas."),
    Nebula("vela", "Vela Supernova Remnant", "NAME Vela SNR", "Vela SNR", image="halpha", card_deg=10.0,
           size_px=2048, kind="supernova remnant",
           dist_pc=287.0, dist_ref="Dodson et al. 2003 (ApJ 596, 1137), the Vela pulsar's parallax",
           description="The remains of a supernova seen from Earth about 11,000 years ago, one of the nearest. Its "
                       "shell, 8 degrees across, is a web of faint filaments; the star's core survives as the "
                       "Vela pulsar, a neutron star spinning 11 times a second."),
    Nebula("gum", "Gum Nebula", "NAME GUM Nebula", "Gum 12", image="halpha", card_deg=42.0, size_px=4096,
           center=(128.0, -43.0), kind="emission nebula (H II region)",
           dist_pc=450.0, dist_ref="approximate: its centre (Purcell et al. 2015, ApJ 804, 112)",
           description="The largest nebula in our sky, 36 degrees across, spanning Puppis and Vela, and too faint "
                       "to see by eye. It may be the very old remnant of a supernova, or a bubble blown by hot "
                       "stars such as zeta Puppis and gamma Velorum; the Vela supernova remnant lies within it."),

    # Dark clouds: a name, a place and a description (a card adds light, so it cannot show darkness;
    # the stars behind the cloud are already missing from the sky).
    Nebula("coalsack", "Coalsack", "NAME Coalsack Nebula", "Coalsack Nebula", image="", card_deg=7.0,
           kind="dark nebula", dist_pc=189.0, dist_ref="Zucker et al. 2020 (A&A 633, A51), dust distance",
           description="The most prominent dark nebula in the sky, a patch of the southern Milky Way beside the "
                       "Southern Cross where a cloud of dust about 190 parsecs away hides the stars behind it. "
                       "Australian Aboriginal astronomy sees it as the head of the Emu in the Sky."),
    Nebula("pipe", "Pipe Nebula", "NAME Pipe Nebula", "Barnard 59,Barnard 65,Barnard 66,Barnard 67,Barnard 78",
           image="", card_deg=7.0, center=(259.0, -26.0), kind="dark nebula",
           dist_pc=163.0, dist_ref="Dzib et al. 2018, Gaia DR2",
           description="A dark cloud in Ophiuchus shaped like a tobacco pipe, plain against the bright Milky Way "
                       "toward the Galactic centre; with the Snake Nebula it forms the 'Dark Horse'. Its cold, "
                       "dense cores are the seeds of future stars, though few have formed yet."),
]

KIND = {"HII": "emission nebula (H II region)", "PN": "planetary nebula", "SNR": "supernova remnant",
        "RNe": "reflection nebula", "OpC": "emission nebula (H II region)"}


# ---- sources --------------------------------------------------------------------------------

def simbad_info(refetch: bool) -> pd.DataFrame:
    ids = sorted({n.simbad for n in NEBULAE} | {n.dist_simbad for n in NEBULAE if n.dist_simbad}
                 | {g.simbad for g in GALAXIES})
    quoted = ",".join("'" + i.replace("'", "''") + "'" for i in ids)
    q = ("SELECT i.id AS ident, b.main_id, b.otype, b.ra, b.dec, b.plx_value, b.plx_err, b.plx_bibcode, "
         "b.galdim_majaxis, b.galdim_minaxis FROM ident AS i JOIN basic AS b ON b.oid = i.oidref "
         f"WHERE i.id IN ({quoted})")
    path = net.raw_dir("nebulae") / "simbad.csv"

    def load(again: bool) -> pd.DataFrame:
        net.cached(path, lambda: net.first_working(
            net.SIMBAD_TAP, lambda u: net.get(u, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv", "QUERY": q})),
            again)
        t = pd.read_csv(path, keep_default_na=False, na_values=[""])
        t["key"] = t["ident"].map(_norm)
        return t.set_index("key")

    t = load(refetch)
    if not refetch and not {_norm(i) for i in ids} <= set(t.index):  # cached before an object was added
        t = load(True)
    return t


def _norm(ident: str) -> str:
    return " ".join(str(ident).split()).upper()


def _tidy_credit(text: str) -> str:
    """The page's credit line as one clean line: no spaces around slashes, and a separator before
    the processing credit, which the page sets on a line of its own."""
    text = re.sub(r"\s*/\s*", "/", " ".join(text.split()))
    return re.sub(r"(?<=[^,;]) (Image processing:)", r"; \1", text, flags=re.I)


def observatory_image(image: str, refetch: bool) -> tuple[np.ndarray, dict]:
    """An ESO or NOIRLab image ("eso:<id>") and its sky placement from its page: centre, field of
    view, orientation, credit; the image itself is the largest JPEG up to 4k the page offers."""
    archive, iid = image.split(":", 1)
    page_url, who = ARCHIVES[archive]
    page_url = page_url.format(id=iid)
    raw = net.raw_dir("nebulae")
    page = net.cached(raw / f"{iid}.html", lambda: net.get(page_url, allow_html=True), refetch)
    html = page.read_text("utf-8", "replace")
    text = re.sub(r"\s+", " ", re.sub(r"<[^>]+>", " ", html)).replace("&deg;", "°").replace("&deg", "°")
    ra = re.search(r"Position \(RA\): (\d+) (\d+) ([\d.]+)", text)
    dec = re.search(r"Position \(Dec\): ([-+]?)(\d+)° (\d+)' ([\d.]+)", text)
    fov = re.search(r"Field of view: ([\d.]+) x ([\d.]+) arcminutes", text)
    orient = re.search(r"Orientation: North is ([\d.]+)° (left|right) of vertical", text)
    credit = re.search(r"Credit: (.+?) (?:Usage of|About the Image)", text)
    links = {m.group(1): m.group(0)[6:-1] for m in
             re.finditer(r'href="https://[^"]+/images/(publicationjpg|large|screen)/' + re.escape(iid) + r'\.jpg"', html)}
    url = links.get("publicationjpg") or links.get("large") or links.get("screen")
    if not (ra and dec and fov and orient and credit and url):
        raise net.ServiceError(f"{image}: no coordinates, credit or image link on its page")
    sign = -1.0 if dec.group(1) == "-" else 1.0
    place = {
        "ra": 15.0 * (int(ra.group(1)) + int(ra.group(2)) / 60 + float(ra.group(3)) / 3600),
        "dec": sign * (int(dec.group(2)) + int(dec.group(3)) / 60 + float(dec.group(4)) / 3600),
        "width_arcmin": float(fov.group(1)), "height_arcmin": float(fov.group(2)),
        "north_deg": float(orient.group(1)) * (1.0 if orient.group(2) == "right" else -1.0),
        "credit": _tidy_credit(credit.group(1)), "licence": OBSERVATORY_LICENCE, "source_url": page_url,
    }
    jpg = net.cached(raw / f"{iid}.jpg", lambda: net.get(url, timeout=600), refetch)
    return _load(jpg.read_bytes()), place


HALPHA_HIPS = "CDS/P/SHASSA/FL"  # SHASSA, continuum-subtracted hydrogen-alpha (south of dec +15)
HALPHA_CREDIT = "SHASSA (Southern H-Alpha Sky Survey Atlas, Gaustad et al. 2001; CDS hips2fits)"
HALPHA_LICENCE = "SHASSA: supported by the National Science Foundation; free use with credit"


def mosaic(cid: str, ra: float, dec: float, card_deg: float, size_px: int, hips: str,
           refetch: bool) -> tuple[np.ndarray, dict]:
    """A survey image of size_px square on one gnomonic grid centred on (ra, dec), north up, fetched
    from hips2fits in TILE-square pieces (each cached): DSS2 colour as (n, n, 3) sRGB in 0..1, a
    single-band survey as (n, n) linear values (FITS; NaN where it has no data). Its scale makes
    the tangent plane's half-width tan(card / 2), as the engine's card (and sky_to_pixel) take it."""
    import json
    n = size_px
    tile = min(TILE, n)
    colour = hips.endswith("color")
    cdelt = math.degrees(2.0 * math.tan(math.radians(card_deg) / 2.0) / n)
    img = np.zeros((n, n, 3) if colour else (n, n), np.float32)
    for i in range(n // tile):          # tile rows, from the south (FITS y runs north)
        for j in range(n // tile):      # tile columns, from the east (x runs west)
            wcs = {"NAXIS": 2, "NAXIS1": tile, "NAXIS2": tile, "CTYPE1": "RA---TAN", "CTYPE2": "DEC--TAN",
                   "CRVAL1": ra, "CRVAL2": dec, "CDELT1": -cdelt, "CDELT2": cdelt, "RADESYS": "ICRS",
                   "CRPIX1": n / 2 + 0.5 - tile * j, "CRPIX2": n / 2 + 0.5 - tile * i}
            fmt = "png" if colour else "fits"
            params = {"hips": hips, "wcs": json.dumps(wcs), "format": fmt}
            name = f"dss_{cid}_{n}_{i}_{j}.png" if colour else f"{hips.replace('/', '_')}_{cid}_{n}_{i}_{j}.fits"
            path = net.cached(net.raw_dir("nebulae") / name, lambda: net.get(HIPS2FITS, params, timeout=600), refetch)
            if colour:
                piece = np.asarray(Image.open(path).convert("RGB"), np.float32) / 255.0
            else:
                piece = read_fits_image(path.read_bytes())[::-1]   # FITS row 0 is south
            y0 = n - tile * (i + 1)     # the image's row 0 is north
            img[y0:y0 + tile, tile * j:tile * (j + 1)] = piece
    credit, licence = (DSS_CREDIT, DSS_LICENCE) if colour else (HALPHA_CREDIT, HALPHA_LICENCE)
    place = {"ra": ra, "dec": dec, "width_arcmin": card_deg * 60, "height_arcmin": card_deg * 60,
             "north_deg": 0.0, "credit": credit, "licence": licence,
             "source_url": "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"}
    return img, place


def dss_mosaic(gal: Galaxy, ra: float, dec: float, refetch: bool) -> tuple[np.ndarray, dict]:
    return mosaic(gal.id, ra, dec, gal.card_deg, gal.size_px, "CDS/P/DSS2/color", refetch)


def read_fits_image(data: bytes) -> np.ndarray:
    """A FITS file's primary image as float32 (rows as stored: row 0 is the first, FITS y = 1),
    BSCALE and BZERO applied, blanks as NaN."""
    cards, pos = {}, 0
    while True:
        block = data[pos:pos + 2880].decode("ascii", "replace")
        pos += 2880
        done = False
        for k in range(0, 2880, 80):
            card = block[k:k + 80]
            key = card[:8].strip()
            if key == "END":
                done = True
                break
            if card[8:10] == "= ":
                cards[key] = card[10:].split("/")[0].strip().strip("'").strip()
        if done:
            break
    bitpix, w, h = int(cards["BITPIX"]), int(cards["NAXIS1"]), int(cards["NAXIS2"])
    dtype = {8: ">u1", 16: ">i2", 32: ">i4", -32: ">f4", -64: ">f8"}[bitpix]
    a = np.frombuffer(data, dtype, w * h, pos).reshape(h, w).astype(np.float32)
    if bitpix > 0 and "BLANK" in cards:
        a[np.frombuffer(data, dtype, w * h, pos).reshape(h, w) == int(cards["BLANK"])] = np.nan
    return a * float(cards.get("BSCALE", 1.0)) + float(cards.get("BZERO", 0.0))


def drawn_stars(ra: float, dec: float, radius_deg: float, build_dir: Path, cut: float) -> pd.DataFrame:
    """The stars the engine draws as points near (ra, dec): Gaia's to G = cut (the gaia stage's
    downloads) and the catalogue's (V, as G)."""
    from . import gaia_stars
    g = gaia_stars.fetch(False) if cut > 9.0 else pd.DataFrame(columns=["ra", "dec", "phot_g_mean_mag"])
    g = g[g["phot_g_mean_mag"] < cut].rename(columns={"phot_g_mean_mag": "g"})[["ra", "dec", "g"]]
    c = pd.read_csv(build_dir / "stars.info.tsv", sep="\t", usecols=["ra_deg", "dec_deg", "app_mag"])
    c = c.rename(columns={"ra_deg": "ra", "dec_deg": "dec", "app_mag": "g"}).dropna()
    t = pd.concat([g, c], ignore_index=True)
    a0, d0 = math.radians(ra), math.radians(dec)
    a, d = np.radians(t["ra"].to_numpy(float)), np.radians(t["dec"].to_numpy(float))
    cos_sep = np.sin(d0) * np.sin(d) + np.cos(d0) * np.cos(d) * np.cos(a - a0)
    return t[cos_sep > math.cos(math.radians(radius_deg))].reset_index(drop=True)


def _load(data: bytes) -> np.ndarray:
    im = Image.open(io.BytesIO(data)).convert("RGB")
    s = MAX_SIZE / max(im.size)
    if s < 1:
        im = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def _dr4_cone(ra: float, dec: float, radius_deg: float, g_lim: float) -> bytes | None:
    """The stars in a cone from the local copy of Gaia DR4's columns (sc-pipeline star-tree), as
    CSV; None when it is not on disk. The files hold compact patches of sky, and their Parquet
    statistics bound each one's ra and dec, so only the few files the cone touches are read."""
    import pyarrow.parquet as pq
    files = sorted((net.raw_dir("gaia_dr4") / "columns").glob("*.parquet"))
    if len(files) < 2800:                                       # absent, or not fully fetched
        return None
    half_ra = 180.0 if abs(dec) + radius_deg >= 89.0 else radius_deg / math.cos(math.radians(dec)) + 1e-3
    parts = []
    for f in files:
        md = pq.ParquetFile(f).metadata
        names = [md.schema.column(i).name for i in range(md.num_columns)]
        lo = {n: math.inf for n in ("ra", "dec")}
        hi = {n: -math.inf for n in ("ra", "dec")}
        for g in range(md.num_row_groups):
            for n in ("ra", "dec"):
                st = md.row_group(g).column(names.index(n)).statistics
                lo[n], hi[n] = min(lo[n], st.min), max(hi[n], st.max)
        if hi["dec"] < dec - radius_deg or lo["dec"] > dec + radius_deg:
            continue
        if half_ra < 180.0 and not any(lo["ra"] <= ra + k + half_ra and hi["ra"] >= ra + k - half_ra
                                       for k in (-360.0, 0.0, 360.0)):
            continue
        t = pq.read_table(f, columns=["ra", "dec", "phot_g_mean_mag"]).to_pandas()
        parts.append(t[t["phot_g_mean_mag"] < g_lim])
    t = pd.concat(parts, ignore_index=True).rename(columns={"phot_g_mean_mag": "g"}).astype(float)
    a0, d0, a, d = (np.radians(v) for v in (ra, dec, t["ra"].to_numpy(), t["dec"].to_numpy()))
    cos_sep = np.sin(d0) * np.sin(d) + np.cos(d0) * np.cos(d) * np.cos(a - a0)
    return t[cos_sep > math.cos(math.radians(radius_deg))].to_csv(index=False).encode()


def gaia_stars(nid: str, ra: float, dec: float, radius_deg: float, refetch: bool) -> pd.DataFrame:
    """Gaia's stars in a photo's field, to fit its astrometry: from the local DR4 columns when
    they are on disk, else from ESA's archive (Gaia DR3) as an async job, which queues rather
    than timing out."""
    # G < 18 within half a degree; a wider field goes less deep, so that the count, which grows
    # about 0.35 dex a magnitude, stays near the same.
    g_lim = 18.0 - max(0.0, 2.0 * math.log10(radius_deg / 0.5)) / 0.35
    # gaia_source_lite: the same rows with fewer columns. On the full table ESA's archive aborts
    # crowded Galactic-plane fields (Carina) at its 60 s limit; the lite table answers in seconds.
    q = ("SELECT ra, dec, phot_g_mean_mag AS g FROM gaiadr3.gaia_source_lite WHERE "
         f"1 = CONTAINS(POINT('ICRS', ra, dec), CIRCLE('ICRS', {ra:.6f}, {dec:.6f}, {radius_deg:.5f})) "
         f"AND phot_g_mean_mag < {g_lim:.2f}")
    path = net.raw_dir("nebulae") / f"gaia_{nid}.csv"
    net.cached(path, lambda: _dr4_cone(ra, dec, radius_deg, g_lim) or net.tap_async(
        sky.GAIA_TAP, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv", "MAXREC": "500000", "QUERY": q}),
        refetch)
    return pd.read_csv(path)


# ---- geometry -------------------------------------------------------------------------------

def sky_to_pixel(ra, dec, place: dict, w: int, h: int) -> tuple[np.ndarray, np.ndarray]:
    """ICRS (deg) -> image pixel (x right, y down), for a gnomonic image centred on place's
    centre, place['width_arcmin'] across, north place['north_deg'] clockwise of vertical."""
    a0, d0 = np.radians(place["ra"]), np.radians(place["dec"])
    a, d = np.radians(np.asarray(ra, float)), np.radians(np.asarray(dec, float))
    cosc = np.sin(d0) * np.sin(d) + np.cos(d0) * np.cos(d) * np.cos(a - a0)
    xi = np.cos(d) * np.sin(a - a0) / cosc                                         # east
    eta = (np.cos(d0) * np.sin(d) - np.sin(d0) * np.cos(d) * np.cos(a - a0)) / cosc  # north
    # Radians of tangent plane per pixel: the half-width is tan(width / 2), as the engine's card.
    scale = 2.0 * np.tan(np.radians(place["width_arcmin"] / 60.0) / 2.0) / w
    west, north = -xi / scale, eta / scale
    phi = np.radians(place["north_deg"])
    x = w / 2 + west * np.cos(phi) + north * np.sin(phi)
    y = h / 2 - (north * np.cos(phi) - west * np.sin(phi))
    return x, y


def pixel_to_sky(x, y, place: dict, w: int, h: int) -> tuple[np.ndarray, np.ndarray]:
    """Image pixel (x right, y down) -> ICRS (deg): sky_to_pixel's inverse."""
    scale = 2.0 * np.tan(np.radians(place["width_arcmin"] / 60.0) / 2.0) / w
    phi = np.radians(place["north_deg"])
    dx, dy = np.asarray(x, float) - w / 2, h / 2 - np.asarray(y, float)
    west, north = dx * np.cos(phi) - dy * np.sin(phi), dx * np.sin(phi) + dy * np.cos(phi)
    xi, eta = -west * scale, north * scale
    a0, d0 = np.radians(place["ra"]), np.radians(place["dec"])
    rho = np.hypot(xi, eta)
    c = np.arctan(rho)
    with np.errstate(invalid="ignore", divide="ignore"):
        dec = np.arcsin(np.cos(c) * np.sin(d0) + np.where(rho > 0, eta * np.sin(c) * np.cos(d0) / rho, 0.0))
    ra = a0 + np.arctan2(xi * np.sin(c), rho * np.cos(d0) * np.cos(c) - eta * np.sin(d0) * np.sin(c))
    return np.degrees(ra) % 360, np.degrees(dec)


def window_on(other: dict, place: dict, w: int, h: int, step: int = 8) -> np.ndarray:
    """(h, w): another card's window (its soft-edged ellipse) over this card's pixels, computed on
    a grid every `step` pixels and filled in bilinearly."""
    gy, gx = np.arange(0, h + step, step, dtype=float), np.arange(0, w + step, step, dtype=float)
    xx, yy = np.meshgrid(gx, gy)
    ra, dec = pixel_to_sky(xx + 0.5, yy + 0.5, place, w, h)
    ow, oh = 1000.0, 1000.0 * other["height_arcmin"] / other["width_arcmin"]
    a0, d0 = np.radians(other["ra"]), np.radians(other["dec"])
    a, d = np.radians(ra), np.radians(dec)
    front = np.sin(d0) * np.sin(d) + np.cos(d0) * np.cos(d) * np.cos(a - a0) > 0
    with np.errstate(invalid="ignore", divide="ignore"):
        u, v = sky_to_pixel(ra, dec, other, ow, oh)
    coarse = np.where(front, window(u / ow, v / oh), 0.0)
    fy, fx = (np.arange(h) + 0.5) / step, (np.arange(w) + 0.5) / step
    y0, x0 = np.minimum(fy.astype(int), len(gy) - 2), np.minimum(fx.astype(int), len(gx) - 2)
    ty, tx = (fy - y0)[:, None], (fx - x0)[None, :]
    c00, c01 = coarse[y0][:, x0], coarse[y0][:, x0 + 1]
    c10, c11 = coarse[y0 + 1][:, x0], coarse[y0 + 1][:, x0 + 1]
    return ((c00 * (1 - tx) + c01 * tx) * (1 - ty) + (c10 * (1 - tx) + c11 * tx) * ty).astype(np.float32)


def overlaps(a: dict, b: dict) -> bool:
    """Whether two cards' windows can meet (their centres closer than the sum of their reaches)."""
    ua = sky._unit(a["ra"], a["dec"])
    ub = sky._unit(b["ra"], b["dec"])
    sep = math.degrees(math.acos(float(np.clip(ua @ ub, -1, 1))))
    reach = lambda p: 0.5 * math.hypot(p["width_arcmin"], p["height_arcmin"]) / 60.0
    return sep < reach(a) + reach(b)


def window(u, v):
    """The card's fade at fractional image position (u, v) in [0, 1]: 1 inside an ellipse
    filling 3/4 of the image, falling smoothly to 0 at the ellipse touching its edges, so no card
    shows its rectangle. sky.mask_nebulae takes the same shape out of the dome."""
    r = np.hypot((np.asarray(u) - 0.5) / 0.5, (np.asarray(v) - 0.5) / 0.5)
    t = np.clip((1.0 - r) / 0.25, 0.0, 1.0)
    return t * t * (3 - 2 * t)


def edge_window(h: int, w: int) -> np.ndarray:
    return window(((np.arange(w) + 0.5) / w)[None, :], ((np.arange(h) + 0.5) / h)[:, None])


# ---- image processing -----------------------------------------------------------------------

def srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055)


LUMA = np.array([0.2126, 0.7152, 0.0722])


def _points(img: np.ndarray, k1: float, k2: float) -> tuple[np.ndarray, np.ndarray]:
    """(residual over a 7-pixel median, mask of points brighter than the median by k1 + k2 x it)."""
    im8 = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
    med = (np.asarray(im8.filter(ImageFilter.MedianFilter(7)), np.float32) / 255.0) @ LUMA
    res = img @ LUMA - med
    return res, res > k1 + k2 * med


def detect_stars(img: np.ndarray, n: int = 150) -> np.ndarray:
    """Pixel positions (x, y) of compact points: local maxima of the residual over a median, at
    full, half and quarter resolution (a bright star is too big to stand out at full resolution),
    the n strongest at each scale."""
    out = []
    h, w, _ = img.shape
    for f in (1, 2, 4):
        im = img if f == 1 else np.asarray(Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
                                           .resize((w // f, h // f), Image.BOX), np.float32) / 255.0
        res, pts = _points(im, 0.05, 0.1)
        res8 = Image.fromarray((np.clip(res, 0, 1) * 255).astype(np.uint8))
        peak = np.asarray(res8.filter(ImageFilter.MaxFilter(9)), np.float32) / 255.0
        ys, xs = np.nonzero(pts & (np.abs(res - peak) < 1.5 / 255.0))
        order = np.argsort(-res[ys, xs])[:n]
        out.append(np.stack([(xs[order] + 0.5) * f, (ys[order] + 0.5) * f], axis=1))
    return np.concatenate(out)


def fit_place(img: np.ndarray, stars: pd.DataFrame, place: dict) -> tuple[dict, dict]:
    """Refine an image's centre, scale and orientation on its stars: the published values can be off
    by tens of pixels. The shift is found by voting over all detected-star / Gaia-star pairs, then
    centre, width and rotation are fitted by least squares on the matched pairs."""
    h, w, _ = img.shape
    det = detect_stars(img)
    bright = stars.sort_values("g").head(1000)
    x, y = sky_to_pixel(bright["ra"], bright["dec"], place, w, h)
    inside = (x > 0) & (x < w) & (y > 0) & (y < h)
    pred = np.stack([x[inside], y[inside]], axis=1)[:400]
    if len(det) < 8 or len(pred) < 8:
        return place, {"matched": 0}
    d = (det[:, None, :] - pred[None, :, :]).reshape(-1, 2)
    lim = 0.15 * max(w, h)  # published centres can be ~10 arcmin off (ESO eso1403a)
    d = d[(np.abs(d) < lim).all(axis=1)]
    hist, xe, ye = np.histogram2d(d[:, 0], d[:, 1], bins=int(2 * lim / 3), range=[[-lim, lim], [-lim, lim]])
    i, j = np.unravel_index(np.argmax(hist), hist.shape)
    shift = np.array([(xe[i] + xe[i + 1]) / 2, (ye[j] + ye[j + 1]) / 2])

    p = np.array([place["ra"], place["dec"], place["width_arcmin"], place["north_deg"]])
    ra_b, dec_b = bright["ra"].to_numpy()[inside][:400], bright["dec"].to_numpy()[inside][:400]

    def project(q):
        pl = dict(place, ra=q[0], dec=q[1], width_arcmin=q[2], north_deg=q[3])
        return np.stack(sky_to_pixel(ra_b, dec_b, pl, w, h), axis=1)

    radius, used, rms = 4.0, np.zeros(0, int), float("nan")
    for it in range(6):
        cur = project(p) + (shift if it == 0 else 0.0)
        dist = np.linalg.norm(det[:, None, :] - cur[None, :, :], axis=2)
        k = np.argmin(dist, axis=0)                       # nearest detection to each Gaia star
        used = np.nonzero(dist[k, np.arange(len(cur))] < radius)[0]
        if len(used) < 6:
            return place, {"matched": int(len(used))}
        target = det[k[used]]
        for _ in range(5):                                # Gauss-Newton on (ra, dec, width, north)
            r = (project(p)[used] - target).ravel()
            steps = np.array([1e-4, 1e-4, 1e-3 * p[2], 1e-3])
            J = np.stack([((project(p + np.eye(4)[m] * steps[m])[used] - target).ravel() - r) / steps[m]
                          for m in range(4)], axis=1)
            p = p - np.linalg.lstsq(J, r, rcond=None)[0]
        rms = float(np.sqrt(np.mean(np.sum((project(p)[used] - target) ** 2, axis=1))))
        radius = max(2.0, 3 * rms)
    fitted = dict(place, ra=float(p[0]), dec=float(p[1]), width_arcmin=float(p[2]),
                  height_arcmin=float(place["height_arcmin"] * p[2] / place["width_arcmin"]), north_deg=float(p[3]))
    return fitted, {"matched": int(len(used)), "rms_px": round(rms, 2),
                    "shift_px": round(float(np.linalg.norm(project(np.array([place["ra"], place["dec"], place["width_arcmin"], place["north_deg"]]))[used].mean(0) - project(p)[used].mean(0))), 1)}


def star_mask(img: np.ndarray, stars: pd.DataFrame, place: dict, points: bool = True,
              halo: float = 1.0, growth: float = 0.2) -> np.ndarray:
    """True where a star's light is: the listed stars (radius times halo, growing by 10^growth per
    magnitude brighter) plus, if points, small points standing out of a median-filtered copy."""
    h, w, _ = img.shape
    arcsec_px = place["width_arcmin"] * 60 / w
    mask = np.zeros((h, w), bool)
    x, y = sky_to_pixel(stars["ra"], stars["dec"], place, w, h)
    r_px = halo * (1.5 + 8.0 * 10 ** (-growth * (stars["g"].to_numpy() - 10.0))) / arcsec_px
    r_px = np.maximum(r_px, 2.0)
    inside = (x > -r_px) & (x < w + r_px) & (y > -r_px) & (y < h + r_px)
    for xc, yc, r in zip(x[inside], y[inside], r_px[inside]):
        x0, x1 = int(max(xc - r - 1, 0)), int(min(xc + r + 2, w))
        y0, y1 = int(max(yc - r - 1, 0)), int(min(yc + r + 2, h))
        yy, xx = np.mgrid[y0:y1, x0:x1]
        mask[y0:y1, x0:x1] |= (xx + 0.5 - xc) ** 2 + (yy + 0.5 - yc) ** 2 <= r * r
    if not points:
        return mask
    # Points Gaia's list misses (fainter stars, saturated cores' neighbours): brighter than the
    # local median by a margin, grown by a couple of pixels.
    _, points = _points(img, 0.035, 0.07)
    grown = Image.fromarray((points * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(5))
    return mask | (np.asarray(grown) > 0)


def _sum2(a: np.ndarray) -> np.ndarray:
    h, w = a.shape[:2]
    a = np.pad(a, ((0, h % 2), (0, w % 2)) + ((0, 0),) * (a.ndim - 2), mode="edge")
    return a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]


def _up(a: np.ndarray, h: int, w: int) -> np.ndarray:
    u = np.repeat(np.repeat(a, 2, axis=0), 2, axis=1)[:h, :w]
    # soften the 2x2 blocks (a 3x3 box)
    p = np.pad(u, ((1, 1), (1, 1)) + ((0, 0),) * (u.ndim - 2), mode="edge")
    return sum(p[i:i + h, j:j + w] for i in range(3) for j in range(3)) / 9.0


def inpaint(img: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """Fill img where mask is True from its surroundings (push-pull over a weighted pyramid)."""
    wt = (~mask).astype(np.float32)
    levels = [(img * wt[..., None], wt)]
    while min(levels[-1][1].shape) > 2:
        d, w = levels[-1]
        d2, w2 = _sum2(d), _sum2(w)
        f = np.minimum(w2, 1.0)
        d2 = d2 / np.maximum(w2, 1e-12)[..., None] * f[..., None]
        levels.append((d2, f))
    d, w = levels[-1]
    filled = d / np.maximum(w, 1e-12)[..., None]
    for d, w in reversed(levels[:-1]):
        filled = d + (1.0 - w)[..., None] * _up(filled, *w.shape)
    return filled


def process(img_srgb: np.ndarray, stars: pd.DataFrame, place: dict, vmag: float, points: bool = True,
            halo: float = 1.0, growth: float = 0.2) -> tuple[np.ndarray, float]:
    """-> (sRGB-encoded uint8 image, peak): the texel at 255 is `peak` in sky.MAG_ZERO units."""
    h, w, _ = img_srgb.shape
    clean = inpaint(img_srgb, star_mask(img_srgb, stars, place, points, halo, growth))
    del img_srgb
    lin = srgb_to_linear(np.clip(clean, 0, 1))
    border = np.zeros((h, w), bool)
    b = max(4, int(0.04 * min(h, w)))
    border[:b], border[-b:], border[:, :b], border[:, -b:] = True, True, True, True
    lin = np.clip(lin - np.percentile(lin[border], 25, axis=0), 0, None) * edge_window(h, w)[..., None]
    # Calibrate: total luminance over the card = the nebula's V flux.
    lum = lin @ np.array([0.2126, 0.7152, 0.0722])
    px_arcsec2 = (place["width_arcmin"] * 60 / w) * (place["height_arcmin"] * 60 / h)
    sb = 10 ** (-0.4 * vmag) / (lum.sum() * px_arcsec2)          # V flux per arcsec^2 per unit luminance
    peak_lin = float(lin.max())
    peak = peak_lin * sb * 10 ** (0.4 * sky.MAG_ZERO)
    out = (linear_to_srgb(lin / peak_lin) * 255 + 0.5).astype(np.uint8)
    return out, peak



# ---- build ----------------------------------------------------------------------------------

# DSS's photographic plates spread a star's light far wider than a CCD, and more so the brighter it is.
DSS_HALO, DSS_GROWTH = 2.5, 0.25


EMISSION_SHOWN = 10.0  # the engine's emissionStrength: it draws the dome's hydrogen glow this much brighter


def _area(p: dict) -> float:
    return p["width_arcmin"] * p["height_arcmin"]


def encode(lin: np.ndarray, peak: float | None = None) -> tuple[np.ndarray, float]:
    """Linear RGB in the dome's units -> (sRGB uint8, peak): 255 is peak."""
    peak = float(lin.max()) if peak is None else peak
    peak = peak if peak > 0 else 1.0
    return (linear_to_srgb(lin / peak) * 255 + 0.5).astype(np.uint8), peak


def decode(path: Path, peak: float) -> np.ndarray:
    return srgb_to_linear(np.asarray(Image.open(path).convert("RGB"), np.float32) / 255.0) * peak


def streak_mask(bright: pd.DataFrame, place: dict, w: int, h: int) -> np.ndarray:
    """SHASSA's bright stars: a disc and a bleed trail east and west along the image's rows."""
    arcsec_px = place["width_arcmin"] * 60 / w
    mask = np.zeros((h, w), bool)
    x, y = sky_to_pixel(bright["ra"], bright["dec"], place, w, h)
    for xc, yc, g in zip(x, y, bright["g"].to_numpy()):
        half = 3600 * 1.0 * 10 ** (-0.2 * g) / arcsec_px   # trail half-length
        hw = max(2.0, 240 / arcsec_px)                       # 4' half-height
        r = max(hw, 3600 * 0.15 * 10 ** (-0.2 * g) / arcsec_px)
        x0, x1 = int(max(xc - max(half, r), 0)), int(min(xc + max(half, r) + 1, w))
        y0, y1 = int(max(yc - r, 0)), int(min(yc + r + 1, h))
        if x0 >= x1 or y0 >= y1:
            continue
        yy, xx = np.mgrid[y0:y1, x0:x1]
        mask[y0:y1, x0:x1] |= ((np.abs(yy + 0.5 - yc) <= hw) & (np.abs(xx + 0.5 - xc) <= half)) | \
                              ((xx + 0.5 - xc) ** 2 + (yy + 0.5 - yc) ** 2 <= r * r)
    return mask


def hydrogen_shown(bins: int, refetch: bool) -> np.ndarray:
    """(H, W) the dome's hydrogen glow as the engine draws it: luminance in the dome's units."""
    W, H = 360 * bins, 180 * bins
    ha = sky.halpha_layer(net.raw_dir("halpha"), refetch, W, H)
    return (ha * shown_per_rayleigh()).astype(np.float32)


def shown_per_rayleigh() -> float:
    """The luminance, in the dome's units, the engine draws for one rayleigh of hydrogen glow."""
    rgb, per_rayleigh = sky.emission_color()
    return per_rayleigh * 10 ** (0.4 * sky.MAG_ZERO) * EMISSION_SHOWN * float(LUMA @ rgb)


def dome_hydrogen_vmag(shown: np.ndarray, place: dict, bins_per_deg: int) -> float:
    """The V magnitude of the dome's hydrogen glow, as drawn, under a card's window."""
    H = shown.shape[0]
    rows, cols, win, _ = sky.card_grid(place, H, shown.shape[1])
    b_edges = np.radians(np.linspace(-90.0, 90.0, H + 1))
    omega = (np.radians(1.0 / bins_per_deg) * np.diff(np.sin(b_edges)) * (180 / np.pi * 3600) ** 2)[rows]
    flux = float((shown[np.ix_(rows, cols)] * win * omega[:, None]).sum() * 10 ** (-0.4 * sky.MAG_ZERO))
    return -2.5 * math.log10(max(flux, 1e-30))


def is_survey(r) -> bool:
    """A nebula card made from a survey mosaic (fitted to the dome's hydrogen glow)."""
    return not int(r.get("galaxy", 0) or 0) and str(r.get("credit", "")).startswith(("DSS2", "SHASSA"))


def survey_light_on_dome(r, tex_dir: Path, H: int, W: int):
    """A survey card's light on the dome's texels, in rayleighs of hydrogen glow: (rows, cols, R)."""
    rows, cols, vals, _, _ = card_on_dome(_card_place(r), decode(tex_dir / r["texture"], float(r["peak"])), H, W)
    return rows, cols, vals / shown_per_rayleigh()


SURVEY_BG_BLOCKS = 16     # a survey card's smooth background: a low percentile in blocks this many
SURVEY_BG_PERCENTILE = 10  # across, smoothly joined (the dome keeps the light on larger scales)


def smooth_background(x: np.ndarray, blocks: int = SURVEY_BG_BLOCKS, q: float = SURVEY_BG_PERCENTILE) -> np.ndarray:
    """(h, w) the image's smooth floor: the q-th percentile in each of blocks x blocks cells, joined
    by a bicubic resize. Taking it out leaves a survey plate's structure without its sky fog."""
    h, w = x.shape
    by, bx = -(-h // blocks), -(-w // blocks)
    pad = np.pad(x, ((0, by * blocks - h), (0, bx * blocks - w)), mode="edge")
    grid = np.percentile(pad.reshape(blocks, by, blocks, bx).transpose(0, 2, 1, 3).reshape(blocks, blocks, -1), q, axis=2)
    return np.asarray(Image.fromarray(grid.astype(np.float32), mode="F").resize((w, h), Image.BICUBIC), np.float32)


def card_on_dome(place: dict, lin: np.ndarray, H: int, W: int):
    """The card's luminance averaged over each dome texel it covers: (rows, cols, values), in the
    card's own units (for a survey card, the dome's hydrogen glow as drawn)."""
    h, w = lin.shape[:2]
    lum = lin @ LUMA if lin.ndim == 3 else lin
    rows, cols, win, _ = sky.card_grid(place, H, W)
    ra, dec = sky.texel_icrs(rows, cols, H, W)
    with np.errstate(invalid="ignore", divide="ignore"):
        x, y = sky_to_pixel(ra, dec, place, w, h)
    k = max(1, int(round((180.0 / H * 3600) / (place["width_arcmin"] * 60 / w))))   # pixels per texel
    small = lum[:h // k * k, :w // k * k].reshape(h // k, k, w // k, k).mean(axis=(1, 3))
    xi, yi = np.floor(x / k), np.floor(y / k)
    ok = np.isfinite(xi) & np.isfinite(yi) & (xi >= 0) & (yi >= 0) & (xi < small.shape[1]) & (yi < small.shape[0])
    vals = np.zeros(xi.shape, np.float32)
    vals[ok] = small[yi[ok].astype(int), xi[ok].astype(int)]
    return rows, cols, vals, win, ok


def survey_card(img: np.ndarray, place: dict, stars: pd.DataFrame, shown: np.ndarray,
                smaller: list[dict]) -> tuple[np.ndarray, float, dict]:
    """A survey mosaic as a card: stars and the plate's smooth floor removed, then its light fitted
    (a scale, beside a free zero level) to the dome's hydrogen glow as drawn, at the dome's
    resolution, under the card's window and outside the smaller cards on it (their light is
    theirs). The card then adds the nebula's fine structure to the dome's smooth glow."""
    h, w = img.shape[:2]
    if img.ndim == 2:                                   # single-band hydrogen-alpha
        bad = ~np.isfinite(img)
        x = np.where(bad, 0.0, img).astype(np.float32)
        norm = float(np.percentile(x[~bad], 99.5)) if (~bad).any() else 1.0
        x01 = np.repeat(np.clip(x / max(norm, 1e-9), 0, 1)[..., None], 3, axis=2)
        res, pts = _points(x01, 0.035, 0.07)
        pts |= res < -0.035                             # over-subtracted star residuals
        grown = np.asarray(Image.fromarray((pts * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(5))) > 0
        # Saturated plates (bright stars, the Orion Nebula's core) and their bleed trails: far
        # above the brightest nebulae.
        sat = np.asarray(Image.fromarray(((x > 5 * norm) * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(9))) > 0
        mask = bad | grown | sat | streak_mask(stars[stars["g"] < 4.5], place, w, h)
        clean = inpaint(x[..., None], mask)[..., 0]
        clean = np.clip(clean, 0, None)
        clean = np.clip(clean - smooth_background(clean), 0, None)
        e, _ = sky.emission_color()
        rgb = clean[..., None] * (e / float(LUMA @ e))[None, None, :]
    else:                                               # DSS2 colour
        clean = inpaint(img, star_mask(img, stars, place, True, DSS_HALO, DSS_GROWTH))
        rgb = srgb_to_linear(np.clip(clean, 0, 1))
        rgb = np.clip(rgb - np.stack([smooth_background(rgb[..., c]) for c in range(3)], axis=2), 0, None)
    # The plate's smooth floor is gone: the card holds the nebula's structure, and the dome keeps
    # the smooth glow under it (sky.mask_nebulae takes out only the card's own light).
    H, W = shown.shape
    keep = np.ones((H, W), np.float32)
    for o in smaller:
        g = sky.card_grid(o, H, W)
        if g is not None:
            keep[np.ix_(g[0], g[1])] *= 1.0 - g[2]
    rows, cols, vals, win, ok = card_on_dome(place, rgb, H, W)
    ok &= (win >= 0.99) & (keep[np.ix_(rows, cols)] >= 0.99)
    T = vals[ok]
    L = shown[np.ix_(rows, cols)][ok]
    a, b = np.linalg.lstsq(np.stack([T, np.ones_like(T)], axis=1), L, rcond=None)[0]
    if not a > 0:
        a = float(max(L.sum() - L.min() * len(L), 0) / max(T.sum(), 1e-12))
    corr = float(np.corrcoef(T, L)[0, 1]) if len(T) > 2 else float("nan")
    out = a * rgb * edge_window(h, w)[..., None]
    u8, peak = encode(out)
    # The brightest hydrogen glow the dome draws under the card (in a channel, as peak is): the
    # nebula's smooth light stays there, so the view held on it is exposed for both.
    e, _ = sky.emission_color()
    inner = shown[np.ix_(rows, cols)][win >= 0.5]
    dome_peak = float(inner.max()) / float(LUMA @ e) if inner.size else 0.0
    return u8, peak, {"fit_texels": int(ok.sum()), "fit_corr": round(corr, 3), "dome_peak": dome_peak}


def light_beneath(place: dict, parent: dict, parent_tex: Path) -> float:
    """The V magnitude of a card's light under another card's window (a card it lies in)."""
    plin = decode(parent_tex, parent["peak"]) @ LUMA
    ph, pw = plin.shape
    n = 256
    w, h = n, max(1, round(n * place["height_arcmin"] / place["width_arcmin"]))
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    ra, dec = pixel_to_sky(xx, yy, place, w, h)
    px, py = sky_to_pixel(ra, dec, parent, pw, ph)
    inside = (px >= 0) & (py >= 0) & (px < pw) & (py < ph)
    vals = np.zeros_like(px)
    vals[inside] = plin[py[inside].astype(int), px[inside].astype(int)]
    area = (place["width_arcmin"] * 60 / w) * (place["height_arcmin"] * 60 / h)
    flux = float((vals * window(xx / w, yy / h)).sum() * area * 10 ** (-0.4 * sky.MAG_ZERO))
    return -2.5 * math.log10(max(flux, 1e-30))


def _prelim_place(spec, info: pd.DataFrame, refetch: bool) -> dict:
    """A card's place before its image is processed (observatory images: as published)."""
    if isinstance(spec, Nebula) and spec.image.split(":")[0] in ARCHIVES:
        return observatory_image(spec.image, refetch)[1]
    s = info.loc[_norm(spec.simbad)]
    ra, dec = spec.center if getattr(spec, "center", ()) else (float(s["ra"]), float(s["dec"]))
    return {"ra": ra, "dec": dec, "width_arcmin": spec.card_deg * 60, "height_arcmin": spec.card_deg * 60,
            "north_deg": 0.0}


def _distance(n: Nebula, info: pd.DataFrame) -> tuple[float, str]:
    if n.dist_pc > 0:
        return n.dist_pc, n.dist_ref
    d = info.loc[_norm(n.dist_simbad or n.simbad)]
    ref = f"parallax {float(d['plx_value']):.3f} ± {float(d['plx_err']):.3f} mas ({d['plx_bibcode']}, via SIMBAD)"
    if n.dist_simbad:
        ref += f", of {d['main_id'].strip()}"
    return 1000.0 / float(d["plx_value"]), ref


def _row(spec, s, place: dict, dist: float, ref: str, kind: str, vmag: float, peak: float, tex: str,
         galaxy: bool, stars: int = 0, fit: dict | None = None) -> dict:
    fit = fit or {}
    return {"id": spec.id, "name": spec.name, "aliases": spec.aliases, "kind": kind,
            "simbad_id": str(s["main_id"]).strip(), "ra_deg": round(place["ra"], 6), "dec_deg": round(place["dec"], 6),
            "dist_pc": round(dist, 1), "dist_ref": ref,
            "width_arcmin": round(place["width_arcmin"], 3), "height_arcmin": round(place["height_arcmin"], 3),
            "north_deg": place["north_deg"], "vmag": round(vmag, 2) if vmag else None,
            "peak": float(f"{peak:.5g}") if peak else None, "texture": tex, "galaxy": int(galaxy),
            "credit": place.get("credit", ""), "licence": place.get("licence", ""), "source_url": place.get("source_url", ""),
            "description": spec.description, "stars_masked": stars, "astrometry_stars": fit.get("matched", 0),
            "astrometry_rms_px": fit.get("rms_px"), "max_boost": getattr(spec, "max_boost", 0.0) or None}


def build(build_dir: Path, refetch: bool) -> tuple[pd.DataFrame, dict]:
    from . import gaia_stars as gaia_layer
    info = simbad_info(refetch)
    tex_dir = build_dir / "textures"
    tex_dir.mkdir(exist_ok=True)
    cut = gaia_layer.MAG_LIMIT if (build_dir / "gaia_stars.scst").exists() else 9.0
    bins = 5
    specs = [(g, _prelim_place(g, info, refetch)) for g in GALAXIES] + \
            [(n, _prelim_place(n, info, refetch)) for n in NEBULAE]
    specs.sort(key=lambda sp: -_area(sp[1]))                 # largest first: a card's parent is done before it
    dome = shown = None
    done: dict[str, dict] = {}                               # id -> its row (final place)
    rows = []
    for spec, prelim in specs:
        s = info.loc[_norm(spec.simbad)]
        smaller = [p for o, p in specs if o is not spec and not (isinstance(o, Nebula) and not o.image)
                   and _area(p) < _area(prelim) and overlaps(p, prelim)]
        tex = f"neb_{spec.id}.png"
        if isinstance(spec, Galaxy):
            if dome is None:
                dome, _ = sky.make_dome(sky.fetch(cut, bins, refetch), bins)
            img, place = dss_mosaic(spec, prelim["ra"], prelim["dec"], refetch)
            vmag = spec.vmag or -2.5 * math.log10(sky.galaxy_excess(dome, place, bins))  # the dome's light it takes over
            stars = drawn_stars(place["ra"], place["dec"], 0.75 * spec.card_deg, build_dir, cut)
            out, peak = process(img, stars, place, vmag, points=False, halo=DSS_HALO, growth=DSS_GROWTH)
            del img
            Image.fromarray(out).save(tex_dir / tex, compress_level=6)
            row = _row(spec, s, place, spec.dist_pc, spec.dist_ref, spec.kind, vmag, peak, tex, True, len(stars))
            note = f"{spec.size_px}px, " + (f"V = {vmag:.2f} (RC3)" if spec.vmag else f"light from the dome V = {vmag:.2f}")
        elif not spec.image:                                 # a dark cloud: no image
            dist, ref = _distance(spec, info)
            row = _row(spec, s, prelim, dist, ref, spec.kind, 0.0, 0.0, "", spec.galaxy)
            note = "name and place only"
        elif spec.image in ("dss", "halpha"):
            if shown is None:
                shown = hydrogen_shown(bins, refetch)
            hips = "CDS/P/DSS2/color" if spec.image == "dss" else HALPHA_HIPS
            img, place = mosaic(spec.id, prelim["ra"], prelim["dec"], spec.card_deg, spec.size_px, hips, refetch)
            stars = drawn_stars(place["ra"], place["dec"], 0.75 * spec.card_deg, build_dir, cut)
            out, peak, fit = survey_card(img, place, stars, shown, smaller)
            del img
            Image.fromarray(out).save(tex_dir / tex, compress_level=6)
            dist, ref = _distance(spec, info)
            row = _row(spec, s, place, dist, ref, spec.kind or KIND.get(str(s["otype"]), str(s["otype"])),
                       0.0, peak, tex, spec.galaxy, len(stars))
            row["expose_peak"] = float(f"{max(peak, fit['dome_peak']):.5g}")
            note = f"{spec.size_px}px, fitted to the dome's hydrogen glow on {fit['fit_texels']} texels (r = {fit['fit_corr']})"
        else:                                                # an observatory image
            img, place = observatory_image(spec.image, refetch)
            radius = 0.5 * math.hypot(place["width_arcmin"], place["height_arcmin"]) / 60.0
            gstars = gaia_stars(spec.id, place["ra"], place["dec"], radius, refetch)
            place, fit = fit_place(img, gstars, place)
            vmag = spec.vmag
            if not vmag > 0:                                 # its light: that of the card it lies in,
                parents = [r for r in done.values() if r["texture"] and overlaps(_card_place(r), place)
                           and _area(_card_place(r)) > _area(place)]
                if parents:
                    parent = min(parents, key=lambda r: _area(_card_place(r)))
                    vmag = light_beneath(place, dict(_card_place(r := parent), peak=r["peak"]), tex_dir / r["texture"])
                else:                                        # else the dome's hydrogen glow it replaces
                    if shown is None:
                        shown = hydrogen_shown(bins, refetch)
                    vmag = dome_hydrogen_vmag(shown, place, bins)
            out, peak = process(img, gstars, place, vmag)
            Image.fromarray(out).save(tex_dir / tex, optimize=True)
            dist, ref = _distance(spec, info)
            row = _row(spec, s, place, dist, ref, spec.kind or KIND.get(str(s["otype"]), str(s["otype"])),
                       vmag, peak, tex, spec.galaxy, len(gstars), fit)
            note = f"{img.shape[1]}x{img.shape[0]}, V = {vmag:.2f}, placed on {fit['matched']} stars (rms {fit.get('rms_px')} px)"
        done[spec.id] = row
        rows.append(row)
        print(f"  {spec.name}: {row['dist_pc']:.0f} pc, {note}")
    cuts = cut_under_smaller(rows, tex_dir)
    t = pd.DataFrame(rows)
    return t, {"cards": len(rows), "galaxies": int(t["galaxy"].sum()), "dark": int((t["texture"] == "").sum()),
               "observatory_images": int(sum(n.image.split(":")[0] in ARCHIVES for n in NEBULAE)), "cuts": cuts}


def _card_place(r: dict) -> dict:
    return {"ra": r["ra_deg"], "dec": r["dec_deg"], "width_arcmin": r["width_arcmin"],
            "height_arcmin": r["height_arcmin"], "north_deg": r["north_deg"]}


def cut_under_smaller(rows: list[dict], tex_dir: Path) -> int:
    """Take each smaller card's window out of the larger cards it lies on, so their light is drawn
    once: by the smaller (sharper, or calibrated) card. Returns the cuts made."""
    made = 0
    for a in rows:
        if not a["texture"]:
            continue
        pa = _card_place(a)
        inner = [_card_place(b) for b in rows if b is not a and b["texture"] and _area(_card_place(b)) < _area(pa)
                 and overlaps(_card_place(b), pa)]
        if not inner:
            continue
        lin = decode(tex_dir / a["texture"], a["peak"])
        h, w, _ = lin.shape
        for pb in inner:
            lin *= (1.0 - window_on(pb, pa, w, h))[..., None]
            made += 1
        out, _ = encode(lin, a["peak"])
        Image.fromarray(out).save(tex_dir / a["texture"], compress_level=6)
    return made
