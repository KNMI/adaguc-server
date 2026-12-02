/******************************************************************************
 *
 * Project:  ADAGUC Server
 * Purpose:  ADAGUC OGC Server
 * Author:   Maarten Plieger, plieger "at" knmi.nl, GST - GeoSpatialTeam KNMI
 * Date:     2026-09-10
 *
 ******************************************************************************
 *
 * Copyright 2026, Royal Netherlands Meteorological Institute (KNMI)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ******************************************************************************/

#ifndef CServerConfig_H
#define CServerConfig_H
#include "CXMLSerializerInterface.h"
#include "CDirReader.h"
#include "CColor.h"
#include <cfloat>
#include <cmath>

// Struct for keeping settings for a datapostprocessor. Can be assigned to new structs by assigment operator. Also used in CDataPostProcessor.cpp
struct XMLE_DataPostProcAttributes {
  int postProcIndexInLayer = 0;
  std::string a, b, c, units, algorithm, mode, name, select, standard_name, long_name, variable, directionname, speedname, from_units, offset, stride;
};

struct CServerConfig : CXMLObjectInterface {
  struct XMLE_palette : CXMLObjectInterface {
    XMLE_palette() {
      attr.alpha = 255;
      attr.index = -1;
    }
    struct Cattr {
      int min, max, index, red, green, blue, alpha;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("min" == attrCfg.name) {
        attr.min = parseInt(attrCfg);
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = parseInt(attrCfg);
        return true;
      } else if ("red" == attrCfg.name) {
        attr.red = parseInt(attrCfg);
        return true;
      } else if ("blue" == attrCfg.name) {
        attr.blue = parseInt(attrCfg);
        return true;
      } else if ("green" == attrCfg.name) {
        attr.green = parseInt(attrCfg);
        return true;
      } else if ("alpha" == attrCfg.name) {
        attr.alpha = parseInt(attrCfg);
        return true;
      } else if ("index" == attrCfg.name) {
        attr.index = parseInt(attrCfg);
        return true;
      } else if ("color" == attrCfg.name) { // Hex color like: #A41D23
        if (attrCfg.value.length() > 1 && attrCfg.value.at(0) == '#') {
          CColor color(attrCfg.value);
          attr.red = color.r;
          attr.green = color.g;
          attr.blue = color.b;
          attr.alpha = color.a;
          return true;
        }
      }
      return false;
    }
  };

  struct XMLE_WMSFormat : CXMLObjectInterface {
    struct Cattr {
      std::string name, format, quality;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("quality" == attrCfg.name) {
        attr.quality = attrCfg.value;
        return true;
      } else if ("format" == attrCfg.name) {
        attr.format = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_WMSExceptions : CXMLObjectInterface {
    struct Cattr {
      std::string defaultValue, force;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("defaultvalue" == attrCfg.name) {
        attr.defaultValue = attrCfg.value;
        return true;
      } else if ("force" == attrCfg.name) {
        attr.force = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Logging : CXMLObjectInterface {
    struct Cattr {
      std::string debug;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("debug" == attrCfg.name) {
        attr.debug = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Thinning : CXMLObjectInterface {
    struct Cattr {
      std::string radius;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("radius" == attrCfg.name) {
        attr.radius = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_FilterPoints : CXMLObjectInterface {
    struct Cattr {
      std::string use;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("use" == attrCfg.name) {
        attr.use = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Symbol : CXMLObjectInterface {
    struct Cattr {
      std::string name, coordinates;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("coordinates" == attrCfg.name) {
        attr.coordinates = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Vector : CXMLObjectInterface {
    XMLE_Vector() {
      attr.scale = 1.0;
      attr.outlinewidth = 4.5;
      attr.linewidth = 1.0;
      attr.fontSize = 12;
      attr.discradius = 20;
      attr.min = -DBL_MAX;
      attr.max = DBL_MAX;
    }
    struct Cattr {
      std::string linecolor, plotstationid, vectorstyle, textformat, plotvalue, outlinecolor, textcolor, fillcolor, fontfile;
      float scale;
      double min, max, outlinewidth, fontSize, linewidth, discradius;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("linecolor" == attrCfg.name) {
        attr.linecolor = attrCfg.value;
        return true;
      } else if ("linewidth" == attrCfg.name) {
        attr.linewidth = parseDouble(attrCfg);
        return true;
      } else if ("scale" == attrCfg.name) {
        attr.scale = parseDouble(attrCfg);
        return true;
      } else if ("discradius" == attrCfg.name) {
        attr.discradius = parseDouble(attrCfg);
        return true;
      } else if ("vectorstyle" == attrCfg.name) {
        attr.vectorstyle = attrCfg.value;
        return true;
      } else if ("plotstationid" == attrCfg.name) {
        attr.plotstationid = attrCfg.value;
        return true;
      } else if ("textformat" == attrCfg.name) {
        attr.textformat = attrCfg.value;
        return true;
      } else if ("plotvalue" == attrCfg.name) {
        attr.plotvalue = attrCfg.value;
        return true;
      } else if ("fontfile" == attrCfg.name) {
        attr.fontfile = attrCfg.value;
        return true;
      } else if ("min" == attrCfg.name) {
        attr.min = parseDouble(attrCfg);
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = parseDouble(attrCfg);
        return true;
      } else if ("fontsize" == attrCfg.name) {
        attr.fontSize = parseDouble(attrCfg);
        return true;
      } else if ("outlinewidth" == attrCfg.name) {
        attr.outlinewidth = parseDouble(attrCfg);
        return true;
      } else if ("outlinecolor" == attrCfg.name) {
        attr.outlinecolor = attrCfg.value;
        return true;
      } else if ("textcolor" == attrCfg.name) {
        attr.textcolor = attrCfg.value;
        return true;
      } else if ("fillcolor" == attrCfg.name) {
        attr.fillcolor = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Point : CXMLObjectInterface {
    XMLE_Point() {
      attr.min = -DBL_MAX;
      attr.max = DBL_MAX;

      attr.maxpointspercell = -1;
      attr.maxpointcellsize = -1;
    }
    struct Cattr {
      std::string fillcolor, linecolor, textcolor, textoutlinecolor, fontfile, fontsize, discradius, textradius, dot, textformat, plotstationid, pointstyle, symbol;
      double min, max;
      int maxpointspercell, maxpointcellsize;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("fillcolor" == attrCfg.name) {
        attr.fillcolor = attrCfg.value;
        return true;
      } else if ("linecolor" == attrCfg.name) {
        attr.linecolor = attrCfg.value;
        return true;
      } else if ("textcolor" == attrCfg.name) {
        attr.textcolor = attrCfg.value;
        return true;
      } else if ("textoutlinecolor" == attrCfg.name) {
        attr.textoutlinecolor = attrCfg.value;
        return true;
      } else if ("fontfile" == attrCfg.name) {
        attr.fontfile = attrCfg.value;
        return true;
      } else if ("fontsize" == attrCfg.name) {
        attr.fontsize = attrCfg.value;
        return true;
      } else if ("discradius" == attrCfg.name) {
        attr.discradius = attrCfg.value;
        return true;
      } else if ("textradius" == attrCfg.name) {
        attr.textradius = attrCfg.value;
        return true;
      } else if ("dot" == attrCfg.name) {
        attr.dot = attrCfg.value;
        return true;
      } else if ("textformat" == attrCfg.name) {
        attr.textformat = attrCfg.value;
        return true;
      } else if ("plotstationid" == attrCfg.name) {
        attr.plotstationid = attrCfg.value;
        return true;
      } else if ("pointstyle" == attrCfg.name) {
        attr.pointstyle = attrCfg.value;
        return true;
      } else if ("min" == attrCfg.name) {
        attr.min = parseDouble(attrCfg);
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = parseDouble(attrCfg);
        return true;
      } else if ("symbol" == attrCfg.name) {
        attr.symbol = attrCfg.value;
        return true;
      } else if ("maxpointspercell" == attrCfg.name) {
        attr.maxpointspercell = parseInt(attrCfg);
        return true;
      } else if ("maxpointcellsize" == attrCfg.name) {
        attr.maxpointcellsize = parseInt(attrCfg);
        return true;
      }
      return false;
    }
  };

  struct XMLE_Legend : CXMLObjectInterface {
    std::vector<XMLE_palette> palette;
    struct Cattr {
      std::string name, type, tickround, tickinterval, fixedclasses, file, textformatting;
    } attr;
    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("palette" == elName) {
        return addXmlObj(palette);
      }
      return nullptr;
    }
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("type" == attrCfg.name) {
        attr.type = attrCfg.value;
        return true;
      } else if ("file" == attrCfg.name) {
        attr.file = attrCfg.value;
        return true;
      } else if ("tickround" == attrCfg.name) {
        attr.tickround = attrCfg.value;
        return true;
      } else if ("tickinterval" == attrCfg.name) {
        attr.tickinterval = attrCfg.value;
        return true;
      } else if ("fixedclasses" == attrCfg.name || "fixed" == attrCfg.name) {
        attr.fixedclasses = attrCfg.value;
        return true;
      } else if ("textformatting" == attrCfg.name) {
        attr.textformatting = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_Scale : CXMLObjectInterface {};
  struct XMLE_Offset : CXMLObjectInterface {};
  struct XMLE_Min : CXMLObjectInterface {};
  struct XMLE_Max : CXMLObjectInterface {};

  /*Deprecated*/
  struct XMLE_ContourIntervalL : CXMLObjectInterface {};
  /*Deprecated*/
  struct XMLE_ContourIntervalH : CXMLObjectInterface {};

  struct XMLE_ContourLine : CXMLObjectInterface {
    struct Cattr {
      std::string width, dashing, linecolor, textcolor, textstrokecolor, classes, interval, textformatting, textsize, textstrokewidth;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("width" == attrCfg.name) {
        attr.width = attrCfg.value;
        return true;
      } else if ("dashing" == attrCfg.name) {
        attr.dashing = attrCfg.value;
        return true;
      } else if ("linecolor" == attrCfg.name) {
        attr.linecolor = attrCfg.value;
        return true;
      } else if ("textsize" == attrCfg.name) {
        attr.textsize = attrCfg.value;
        return true;
      } else if ("textcolor" == attrCfg.name) {
        attr.textcolor = attrCfg.value;
        return true;
      } else if ("textstrokecolor" == attrCfg.name) {
        attr.textstrokecolor = attrCfg.value;
        return true;
      } else if ("classes" == attrCfg.name) {
        attr.classes = attrCfg.value;
        return true;
      } else if ("interval" == attrCfg.name) {
        attr.interval = attrCfg.value;
        return true;
      } else if ("textformatting" == attrCfg.name) {
        attr.textformatting = attrCfg.value;
        return true;
      } else if ("textstrokewidth" == attrCfg.name) {
        attr.textstrokewidth = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_ShadeInterval : CXMLObjectInterface {
    struct Cattr {
      double min = std::nan(""), max = std::nan("");
      std::string label, fillcolor, bgcolor;
      bool showinlegend = true;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("min" == attrCfg.name) {
        attr.min = parseDouble(attrCfg);
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = parseDouble(attrCfg);
        return true;
      } else if ("label" == attrCfg.name) {
        attr.label = attrCfg.value;
        return true;
      } else if ("fillcolor" == attrCfg.name) {
        attr.fillcolor = attrCfg.value;
        return true;
      } else if ("bgcolor" == attrCfg.name) {
        attr.bgcolor = attrCfg.value;
        return true;
      } else if ("showinlegend" == attrCfg.name) {
        if (attrCfg.value == "false") {
          attr.showinlegend = false;
        }
        return true;
      }
      return false;
    }
  };

  struct XMLE_SymbolInterval : CXMLObjectInterface {
    struct Cattr {
      std::string min, max, binary_and;
      std::string file;
      std::string offsetX, offsetY;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("min" == attrCfg.name) {
        attr.min = attrCfg.value;
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = attrCfg.value;
        return true;
      } else if ("file" == attrCfg.name) {
        attr.file = attrCfg.value;
        return true;
      } else if ("binary_and" == attrCfg.name) {
        attr.binary_and = attrCfg.value;
        return true;
      } else if ("offset_x" == attrCfg.name) {
        attr.offsetX = attrCfg.value;
        return true;
      } else if ("offset_y" == attrCfg.name) {
        attr.offsetY = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_SmoothingFilter : CXMLObjectInterface {};
  struct XMLE_StandardNames : CXMLObjectInterface {
    struct Cattr {
      std::string units, standard_name, variable_name;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("units" == attrCfg.name) {
        attr.units = attrCfg.value;
        return true;
      } else if ("standard_name" == attrCfg.name) {
        attr.standard_name = attrCfg.value;
        return true;
      } else if ("variable_name" == attrCfg.name) {
        attr.variable_name = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_LegendGraphic : CXMLObjectInterface {
    struct Cattr {
      std::string value;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("value" == attrCfg.name) {
        attr.value = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Log : CXMLObjectInterface {};
  struct XMLE_ValueRange : CXMLObjectInterface {
    struct Cattr {
      std::string min, max;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("min" == attrCfg.name) {
        attr.min = attrCfg.value;
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_ContourFont : CXMLObjectInterface {
    struct Cattr {
      std::string location, size;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("size" == attrCfg.name) {
        attr.size = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_TitleFont : CXMLObjectInterface {
    struct Cattr {
      std::string location, size;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("size" == attrCfg.name) {
        attr.size = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_SubTitleFont : CXMLObjectInterface {
    struct Cattr {
      std::string location, size;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("size" == attrCfg.name) {
        attr.size = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_DimensionFont : CXMLObjectInterface {
    struct Cattr {
      std::string location, size;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("size" == attrCfg.name) {
        attr.size = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_GridFont : CXMLObjectInterface {
    struct Cattr {
      std::string location, size;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("size" == attrCfg.name) {
        attr.size = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_LegendFont : XMLE_GridFont {
    struct Cattr {
      std::string location, size;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("size" == attrCfg.name) {
        attr.size = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Dir : CXMLObjectInterface {
    struct Cattr {
      std::string basedir, prefix, name, hidden;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("prefix" == attrCfg.name) {
        attr.prefix = attrCfg.value;
        return true;
      } else if ("basedir" == attrCfg.name) {
        attr.basedir = attrCfg.value;
        return true;
      } else if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("hidden" == attrCfg.name) {
        attr.hidden = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_ImageText : CXMLObjectInterface {
    struct Cattr {
      std::string attribute;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("attribute" == attrCfg.name) {
        attr.attribute = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_AutoResource : CXMLObjectInterface {
    std::vector<XMLE_Dir> Dir;
    std::vector<XMLE_ImageText> ImageText;
    struct Cattr {
      std::string enableautoopendap, enablelocalfile;
    } attr;

    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Dir" == elName) {
        return addXmlObj(Dir);
      } else if ("ImageText" == elName) {
        return addXmlObj(ImageText);
      }
      return nullptr;
    }

    bool addAttribute(const attribute &attrCfg) {
      if ("enableautoopendap" == attrCfg.name) {
        attr.enableautoopendap = attrCfg.value;
        return true;
      } else if ("enablelocalfile" == attrCfg.name) {
        attr.enablelocalfile = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Dataset : CXMLObjectInterface {
    struct Cattr {
      std::string enabled, location, hidden, name;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("enabled" == attrCfg.name) {
        attr.enabled = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      } else if ("hidden" == attrCfg.name) {
        attr.hidden = attrCfg.value;
        return true;
      } else if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  /* A bucket on S3 with dataset configurations and Zarr stores, see CServerParams::addS3Buckets */
  struct XMLE_S3Bucket : CXMLObjectInterface {
    struct Cattr {
      std::string name, location, configpath, datapath, region, hidden;
      bool hasConfigPath = false, hasDataPath = false;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      } else if ("configpath" == attrCfg.name) {
        attr.configpath = attrCfg.value;
        attr.hasConfigPath = true;
        return true;
      } else if ("datapath" == attrCfg.name) {
        attr.datapath = attrCfg.value;
        attr.hasDataPath = true;
        return true;
      } else if ("region" == attrCfg.name) {
        attr.region = attrCfg.value;
        return true;
      } else if ("hidden" == attrCfg.name) {
        attr.hidden = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  /* A directory with a configuration file for each S3Bucket, named after the bucket: see CServerParams::addS3BucketOfList */
  struct XMLE_S3BucketList : CXMLObjectInterface {
    struct Cattr {
      std::string location;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Include : CXMLObjectInterface {
    struct Cattr {
      std::string location;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("location" == attrCfg.name) {
        attr.location = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_IncludeStyle : CXMLObjectInterface {
    struct Cattr {
      std::string name;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_NameMapping : CXMLObjectInterface {
    struct Cattr {
      std::string name, title, abstract;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("title" == attrCfg.name) {
        attr.title = attrCfg.value;
        return true;
      } else if ("abstract" == attrCfg.name) {
        attr.abstract = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_FeatureInterval : CXMLObjectInterface {
    struct Cattr {
      std::string match, matchid, bgcolor, label, fillcolor, linecolor, linewidth, bordercolor, borderwidth;
      std::string labelfontfile, labelfontsize, labelcolor, labelpropertyname, labelpropertyformat, labelangle;
      std::string labelpadding;
      std::string min, max;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("match" == attrCfg.name) {
        attr.match = attrCfg.value;
        return true;
      } else if ("label" == attrCfg.name) {
        attr.label = attrCfg.value;
        return true;
      } else if ("min" == attrCfg.name) {
        attr.min = attrCfg.value;
        return true;
      } else if ("max" == attrCfg.name) {
        attr.max = attrCfg.value;
        return true;
      } else if ("matchid" == attrCfg.name) {
        attr.matchid = attrCfg.value;
        return true;
      } else if ("fillcolor" == attrCfg.name) {
        attr.fillcolor = attrCfg.value;
        return true;
      } else if ("bgcolor" == attrCfg.name) {
        attr.bgcolor = attrCfg.value;
        return true;
      } else if ("borderwidth" == attrCfg.name || "linewidth" == attrCfg.name) {
        attr.borderwidth = attrCfg.value;
        return true;
      } else if ("bordercolor" == attrCfg.name || "linecolor" == attrCfg.name) {
        attr.bordercolor = attrCfg.value;
        return true;
      } else if ("labelfontsize" == attrCfg.name) {
        attr.labelfontsize = attrCfg.value;
        return true;
      } else if ("labelfontfile" == attrCfg.name) {
        attr.labelfontfile = attrCfg.value;
        return true;
      } else if ("labelcolor" == attrCfg.name) {
        attr.labelcolor = attrCfg.value;
        return true;
      } else if ("labelpropertyname" == attrCfg.name) {
        attr.labelpropertyname = attrCfg.value;
        return true;
      } else if ("labelpropertyformat" == attrCfg.name) {
        attr.labelpropertyformat = attrCfg.value;
        return true;
      } else if ("labelangle" == attrCfg.name) {
        attr.labelangle = attrCfg.value;
        return true;
      } else if ("labelpadding" == attrCfg.name) {
        attr.labelpadding = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Stippling : CXMLObjectInterface {
    struct Cattr {
      std::string distancex, distancey, discradius, mode, color;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("distancex" == attrCfg.name) {
        attr.distancex = attrCfg.value;
        return true;
      } else if ("distancey" == attrCfg.name) {
        attr.distancey = attrCfg.value;
        return true;
      } else if ("discradius" == attrCfg.name) {
        attr.discradius = attrCfg.value;
        return true;
      } else if ("mode" == attrCfg.name) {
        attr.mode = attrCfg.value;
        return true;
      } else if ("color" == attrCfg.name) {
        attr.color = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_RenderMethod : CXMLObjectInterface {};

  struct XMLE_RenderSettings : CXMLObjectInterface {
    struct Cattr {
      std::string settings, striding, scalewidth, scalecontours, renderhint, randomizefeatures, featuresoverlap, rendertextforvectors, cliplegend, interpolationmethod, drawgridboxoutline, drawgrid;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("settings" == attrCfg.name) {
        attr.settings = attrCfg.value;
        return true;
      } else if ("striding" == attrCfg.name) {
        attr.striding = attrCfg.value;
        return true;
      } else if ("renderhint" == attrCfg.name) {
        attr.renderhint = attrCfg.value;
        return true;
      } else if ("scalewidth" == attrCfg.name) {
        attr.scalewidth = attrCfg.value;
        return true;
      } else if ("scalecontours" == attrCfg.name) {
        attr.scalecontours = attrCfg.value;
        return true;
      } else if ("randomizefeatures" == attrCfg.name) {
        attr.randomizefeatures = attrCfg.value;
        return true;
      } else if ("featuresoverlap" == attrCfg.name) {
        attr.featuresoverlap = attrCfg.value;
        return true;
      } else if ("rendertextforvectors" == attrCfg.name) {
        attr.rendertextforvectors = attrCfg.value;
        return true;
      } else if ("cliplegend" == attrCfg.name) {
        attr.cliplegend = attrCfg.value;
        return true;
      } else if ("interpolationmethod" == attrCfg.name) {
        attr.interpolationmethod = attrCfg.value;
        return true;
      } else if ("drawgridboxoutline" == attrCfg.name) {
        attr.drawgridboxoutline = attrCfg.value;
        return true;
      } else if ("drawgrid" == attrCfg.name) {
        attr.drawgrid = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_DataPostProc : CXMLObjectInterface {
    XMLE_DataPostProcAttributes attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("a" == attrCfg.name) {
        attr.a = attrCfg.value;
        return true;
      } else if ("b" == attrCfg.name) {
        attr.b = attrCfg.value;
        return true;
      } else if ("c" == attrCfg.name) {
        attr.c = attrCfg.value;
        return true;
      } else if ("mode" == attrCfg.name) {
        attr.mode = attrCfg.value;
        return true;
      } else if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("units" == attrCfg.name) {
        attr.units = attrCfg.value;
        return true;
      } else if ("select" == attrCfg.name) {
        attr.select = attrCfg.value;
        return true;
      } else if ("standard_name" == attrCfg.name) {
        attr.standard_name = attrCfg.value;
        return true;
      } else if ("variable" == attrCfg.name) {
        attr.variable = attrCfg.value;
        return true;
      } else if ("long_name" == attrCfg.name) {
        attr.long_name = attrCfg.value;
        return true;
      } else if ("algorithm" == attrCfg.name) {
        attr.algorithm = attrCfg.value;
        return true;
      } else if ("directionname" == attrCfg.name) {
        attr.directionname = attrCfg.value;
        return true;
      } else if ("speedname" == attrCfg.name) {
        attr.speedname = attrCfg.value;
        return true;
      } else if ("from_units" == attrCfg.name) {
        attr.from_units = attrCfg.value;
        return true;
      } else if ("offset" == attrCfg.name) {
        attr.offset = attrCfg.value;
        return true;
      } else if ("stride" == attrCfg.name) {
        attr.stride = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Style : CXMLObjectInterface {
    std::vector<XMLE_Thinning> Thinning;
    std::vector<XMLE_Point> Point;
    std::vector<XMLE_Vector> Vector;
    std::vector<XMLE_FilterPoints> FilterPoints;
    std::vector<XMLE_Legend> Legend;
    std::vector<XMLE_Scale> Scale;
    std::vector<XMLE_Offset> Offset;
    std::vector<XMLE_Min> Min;
    std::vector<XMLE_Max> Max;
    std::vector<XMLE_ContourIntervalL> ContourIntervalL;
    std::vector<XMLE_ContourIntervalH> ContourIntervalH;
    std::vector<XMLE_Log> Log;
    std::vector<XMLE_ValueRange> ValueRange;
    std::vector<XMLE_RenderMethod> RenderMethod;
    std::vector<XMLE_ShadeInterval> ShadeInterval;
    std::vector<XMLE_SymbolInterval> SymbolInterval;
    std::vector<XMLE_ContourLine> ContourLine;
    std::vector<XMLE_NameMapping> NameMapping;
    std::vector<XMLE_SmoothingFilter> SmoothingFilter;
    std::vector<XMLE_StandardNames> StandardNames;
    std::vector<XMLE_LegendGraphic> LegendGraphic;
    std::vector<XMLE_FeatureInterval> FeatureInterval;
    std::vector<XMLE_Stippling> Stippling;
    std::vector<XMLE_RenderSettings> RenderSettings;
    std::vector<XMLE_DataPostProc> DataPostProc;
    std::vector<XMLE_IncludeStyle> IncludeStyle;

    struct Cattr {
      std::string name, title, abstract;
    } attr;
    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Thinning" == elName) {
        return addXmlObj(Thinning);
      } else if ("Point" == elName) {
        return addXmlObj(Point);
      } else if ("Vector" == elName) {
        return addXmlObj(Vector);
      } else if ("FilterPoints" == elName) {
        return addXmlObj(FilterPoints);
      } else if ("Legend" == elName) {
        return addXmlObj(Legend);
      } else if ("Scale" == elName) {
        return addXmlObj(Scale);
      } else if ("Offset" == elName) {
        return addXmlObj(Offset);
      } else if ("Min" == elName) {
        return addXmlObj(Min);
      } else if ("Max" == elName) {
        return addXmlObj(Max);
      } else if ("Log" == elName) {
        return addXmlObj(Log);
      } else if ("ValueRange" == elName) {
        return addXmlObj(ValueRange);
      } else if ("ContourIntervalL" == elName) {
        return addXmlObj(ContourIntervalL);
      } else if ("ContourIntervalH" == elName) {
        return addXmlObj(ContourIntervalH);
      } else if ("RenderMethod" == elName) {
        return addXmlObj(RenderMethod);
      } else if ("ShadeInterval" == elName) {
        return addXmlObj(ShadeInterval);
      } else if ("SymbolInterval" == elName) {
        return addXmlObj(SymbolInterval);
      } else if ("ContourLine" == elName) {
        return addXmlObj(ContourLine);
      } else if ("NameMapping" == elName) {
        return addXmlObj(NameMapping);
      } else if ("SmoothingFilter" == elName) {
        return addXmlObj(SmoothingFilter);
      } else if ("StandardNames" == elName) {
        return addXmlObj(StandardNames);
      } else if ("LegendGraphic" == elName) {
        return addXmlObj(LegendGraphic);
      } else if ("FeatureInterval" == elName) {
        return addXmlObj(FeatureInterval);
      } else if ("Stippling" == elName) {
        return addXmlObj(Stippling);
      } else if ("RenderSettings" == elName) {
        return addXmlObj(RenderSettings);
      } else if ("DataPostProc" == elName) {
        return addXmlObj(DataPostProc);

      } else if ("IncludeStyle" == elName) {
        return addXmlObj(IncludeStyle);
      }
      return nullptr;
    }

    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("title" == attrCfg.name) {
        attr.title = attrCfg.value;
        return true;
      }
      if ("abstract" == attrCfg.name) {
        attr.abstract = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_Styles : CXMLObjectInterface {};
  struct XMLE_Title : CXMLObjectInterface {};

  struct XMLE_MetadataURL : CXMLObjectInterface {};

  struct XMLE_AuthorityURL : CXMLObjectInterface {
    struct Cattr {
      std::string name, onlineresource;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("onlineresource" == attrCfg.name) {
        attr.onlineresource = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Identifier : CXMLObjectInterface {
    struct Cattr {
      std::string authority, id;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("id" == attrCfg.name) {
        attr.id = attrCfg.value;
        return true;
      } else if ("authority" == attrCfg.name) {
        attr.authority = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Name : CXMLObjectInterface {
    struct Cattr {
      std::string force;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("force" == attrCfg.name) {
        attr.force = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_Abstract : CXMLObjectInterface {};

  struct XMLE_DataBaseTable : CXMLObjectInterface {};
  struct XMLE_Variable : CXMLObjectInterface {
    struct Cattr {
      std::string orgname, long_name, standard_name, units;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("orgname" == attrCfg.name) {
        attr.orgname = attrCfg.value;
        return true;
      } else if ("long_name" == attrCfg.name) {
        attr.long_name = attrCfg.value;
        return true;
      } else if ("standard_name" == attrCfg.name) {
        attr.standard_name = attrCfg.value;
        return true;
      } else if ("units" == attrCfg.name) {
        attr.units = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_DataReader : CXMLObjectInterface {
    struct Cattr {
      std::string useendtime;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("useendtime" == attrCfg.name) {
        attr.useendtime = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_FilePath : CXMLObjectInterface {
    struct Cattr {
      std::string filter, gfi_openall, ncml, maxquerylimit, retentionperiod, retentiontype;
    } attr;
    void handleValue() { this->elementValue = makeCleanPath(this->elementValue.c_str()); }

    bool addAttribute(const attribute &attrCfg) {
      if ("filter" == attrCfg.name) {
        attr.filter = attrCfg.value;
        return true;
      } else if ("gfi_openall" == attrCfg.name) {
        attr.gfi_openall = attrCfg.value;
        return true;
      } else if ("maxquerylimit" == attrCfg.name) {
        attr.maxquerylimit = attrCfg.value;
        return true;
      } else if ("ncml" == attrCfg.name) {
        attr.ncml = attrCfg.value;
        return true;
      } else if ("retentionperiod" == attrCfg.name) {
        attr.retentionperiod = attrCfg.value;
        return true;
      } else if ("retentiontype" == attrCfg.name) {
        attr.retentiontype = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_TileSettings : CXMLObjectInterface {
    struct Cattr {
      std::string tilewidthpx = "1024", tileheightpx = "1024", minlevel, maxlevel, tilemode, debug, maxtilesinimage, threads, autotile, optimizeextent, tilepath;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("tilemode" == attrCfg.name) {
        attr.tilemode = attrCfg.value;
        return true;
      } else if ("debug" == attrCfg.name) {
        attr.debug = attrCfg.value;
        return true;
      } else if ("tilewidthpx" == attrCfg.name) {
        attr.tilewidthpx = attrCfg.value;
        return true;
      } else if ("tileheightpx" == attrCfg.name) {
        attr.tileheightpx = attrCfg.value;
        return true;
      } else if ("minlevel" == attrCfg.name) {
        attr.minlevel = attrCfg.value;
        return true;
      } else if ("maxlevel" == attrCfg.name) {
        attr.maxlevel = attrCfg.value;
        return true;
      } else if ("maxtilesinimage" == attrCfg.name) {
        attr.maxtilesinimage = attrCfg.value;
        return true;
      } else if ("threads" == attrCfg.name) {
        attr.threads = attrCfg.value;
        return true;
      } else if ("autotile" == attrCfg.name) {
        attr.autotile = attrCfg.value;
        return true;
      } else if ("optimizeextent" == attrCfg.name) {
        attr.optimizeextent = attrCfg.value;
        return true;
      } else if ("tilepath" == attrCfg.name) {
        attr.tilepath = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Group : CXMLObjectInterface {
    struct Cattr {
      std::string value;
      std::string collection;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("value" == attrCfg.name) {
        attr.value = attrCfg.value;
        return true;
      }
      if ("collection" == attrCfg.name) {
        attr.collection = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_LatLonBox : CXMLObjectInterface {
    struct Cattr {
      float minx, miny, maxx, maxy;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("minx" == attrCfg.name) {
        attr.minx = parseDouble(attrCfg);
        return true;
      } else if ("miny" == attrCfg.name) {
        attr.miny = parseDouble(attrCfg);
        return true;
      } else if ("maxx" == attrCfg.name) {
        attr.maxx = parseDouble(attrCfg);
        return true;
      } else if ("maxy" == attrCfg.name) {
        attr.maxy = parseDouble(attrCfg);
        return true;
      }
      return false;
    }
  };

  struct XMLE_Dimension : CXMLObjectInterface {
    struct Cattr {
      std::string name, interval, defaultV, units, quantizeperiod, quantizemethod, fixvalue;
      bool hidden = false;
      std::string type = "dimtype_none";
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("units" == attrCfg.name) {
        attr.units = attrCfg.value;
        return true;
      } else if ("default" == attrCfg.name) {
        attr.defaultV = attrCfg.value;
        return true;
      } else if ("interval" == attrCfg.name) {
        attr.interval = attrCfg.value;
        return true;
      } else if ("quantizeperiod" == attrCfg.name) {
        attr.quantizeperiod = attrCfg.value;
        return true;
      } else if ("fixvalue" == attrCfg.name) {
        attr.fixvalue = attrCfg.value;
        return true;
      } else if ("hidden" == attrCfg.name) {
        attr.hidden = parseBool(attrCfg);
        return true;
      } else if ("quantizemethod" == attrCfg.name) {
        attr.quantizemethod = attrCfg.value;
        return true;
      } else if ("type" == attrCfg.name) {
        if (attrCfg.value == "vertical") {
          attr.type = "dimtype_vertical";
        } else if (attrCfg.value == "custom") {
          attr.type = "dimtype_custom";
        } else if (attrCfg.value == "time") {
          attr.type = "dimtype_time";
        } else if (attrCfg.value == "reference_time") {
          attr.type = "dimtype_reference_time";
        }
        return true;
      }
      return false;
    }
  };

  struct XMLE_Path : CXMLObjectInterface {
    struct Cattr {
      std::string value;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("value" == attrCfg.name) {
        attr.value = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_TempDir : CXMLObjectInterface {
    struct Cattr {
      std::string value;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("value" == attrCfg.name) {
        attr.value = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Environment : CXMLObjectInterface {
    struct Cattr {
      std::string name, defaultVal;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("default" == attrCfg.name) {
        attr.defaultVal = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_Settings : CXMLObjectInterface {
    struct Cattr {
      std::string enablemetadatacache, enablecleanupsystem, cleanupsystemlimit, cache_age_cacheableresources, cache_age_volatileresources;
      std::string enable_edr = "true";
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("enablemetadatacache" == attrCfg.name) {
        attr.enablemetadatacache = attrCfg.value;
        return true;
      } else if ("enablecleanupsystem" == attrCfg.name) {
        attr.enablecleanupsystem = attrCfg.value;
        return true;
      } else if ("cleanupsystemlimit" == attrCfg.name) {
        attr.cleanupsystemlimit = attrCfg.value;
        return true;
      } else if ("cache_age_cacheableresources" == attrCfg.name) {
        attr.cache_age_cacheableresources = attrCfg.value;
        return true;
      } else if ("cache_age_volatileresources" == attrCfg.name) {
        attr.cache_age_volatileresources = attrCfg.value;
        return true;
      } else if ("enable_edr" == attrCfg.name) {
        attr.enable_edr = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_OnlineResource : CXMLObjectInterface {
    struct Cattr {
      std::string value;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("value" == attrCfg.name) {
        attr.value = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_DataBase : CXMLObjectInterface {
    struct Cattr {
      std::string parameters, maxquerylimit;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("parameters" == attrCfg.name) {
        attr.parameters = attrCfg.value;
        return true;
      } else if ("maxquerylimit" == attrCfg.name) {
        attr.maxquerylimit = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_Projection : CXMLObjectInterface {
    struct Cattr {
      std::string id, proj4, invertxyforwms130;
    } attr;
    std::vector<XMLE_LatLonBox> LatLonBox;
    bool addAttribute(const attribute &attrCfg) {
      if ("id" == attrCfg.name) {
        attr.id = attrCfg.value;
        return true;
      } else if ("proj4" == attrCfg.name) {
        attr.proj4 = attrCfg.value;
        return true;
      } else if ("invertxyforwms130" == attrCfg.name) {
        attr.invertxyforwms130 = attrCfg.value;
        return true;
      }
      return false;
    }
    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("LatLonBox" == elName) {
        return addXmlObj(LatLonBox);
      }
      return nullptr;
    }
  };
  struct XMLE_Cache : CXMLObjectInterface {
    struct Cattr {
      std::string enabled, optimizeextent;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("enabled" == attrCfg.name) {
        attr.enabled = attrCfg.value;
        return true;
      } else if ("optimizeextent" == attrCfg.name) {
        attr.optimizeextent = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_WCSFormat : CXMLObjectInterface {
    struct Cattr {
      std::string name, driver, mimetype, options;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      }
      if ("driver" == attrCfg.name) {
        attr.driver = attrCfg.value;
        return true;
      }
      if ("mimetype" == attrCfg.name) {
        attr.mimetype = attrCfg.value;
        return true;
      }
      if ("options" == attrCfg.name) {
        attr.options = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_RootLayer : CXMLObjectInterface {
    std::vector<XMLE_Name> Name;
    std::vector<XMLE_Title> Title;
    std::vector<XMLE_Abstract> Abstract;
    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Name" == elName) {
        return setXmlObj(Name);
      } else if ("Title" == elName) {
        return setXmlObj(Title);
      } else if ("Abstract" == elName) {
        return setXmlObj(Abstract);
      }
      return nullptr;
    }
  };

  struct XMLE_ViewServiceCSW : CXMLObjectInterface {};
  struct XMLE_DatasetCSW : CXMLObjectInterface {};

  struct XMLE_Inspire : CXMLObjectInterface {
    std::vector<XMLE_ViewServiceCSW> ViewServiceCSW;
    std::vector<XMLE_DatasetCSW> DatasetCSW;
    std::vector<XMLE_AuthorityURL> AuthorityURL;
    std::vector<XMLE_Identifier> Identifier;

    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("ViewServiceCSW" == elName) {
        return addXmlObj(ViewServiceCSW);
      } else if ("DatasetCSW" == elName) {
        return addXmlObj(DatasetCSW);
      } else if ("AuthorityURL" == elName) {
        return addXmlObj(AuthorityURL);
      } else if ("Identifier" == elName) {
        return addXmlObj(Identifier);
      }
      return nullptr;
    }
  };

  struct XMLE_WMS : CXMLObjectInterface {
    std::vector<XMLE_Title> Title;
    std::vector<XMLE_Abstract> Abstract;
    std::vector<XMLE_RootLayer> RootLayer;
    std::vector<XMLE_TitleFont> TitleFont;
    std::vector<XMLE_ContourFont> ContourFont;
    std::vector<XMLE_LegendFont> LegendFont;
    std::vector<XMLE_SubTitleFont> SubTitleFont;
    std::vector<XMLE_DimensionFont> DimensionFont;
    std::vector<XMLE_GridFont> GridFont;
    std::vector<XMLE_WMSFormat> WMSFormat;
    std::vector<XMLE_WMSExceptions> WMSExceptions;
    std::vector<XMLE_Inspire> Inspire;

    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Title" == elName) {
        return setXmlObj(Title);
      } else if ("GridFont" == elName) {
        return setXmlObj(GridFont);
      } else if ("Abstract" == elName) {
        return setXmlObj(Abstract);
      } else if ("RootLayer" == elName) {
        return setXmlObj(RootLayer);
      } else if ("WMSFormat" == elName) {
        return addXmlObj(WMSFormat);
      } else if ("WMSExceptions" == elName) {
        return addXmlObj(WMSExceptions);
      } else if ("TitleFont" == elName) {
        return addXmlObj(TitleFont);
      } else if ("ContourFont" == elName) {
        return addXmlObj(ContourFont);
      } else if ("LegendFont" == elName) {
        return setXmlObj(LegendFont);
      } else if ("SubTitleFont" == elName) {
        return addXmlObj(SubTitleFont);
      } else if ("DimensionFont" == elName) {
        return addXmlObj(DimensionFont);
      } else if ("Inspire" == elName) {
        return addXmlObj(Inspire);
      }
      return nullptr;
    }
  };

  struct XMLE_OpenDAP : CXMLObjectInterface {
    struct Cattr {
      std::string enabled, path;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("enabled" == attrCfg.name) {
        attr.enabled = attrCfg.value;
        return true;
      } else if ("path" == attrCfg.name) {
        attr.path = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_WCS : CXMLObjectInterface {
    std::vector<XMLE_Name> Name;
    std::vector<XMLE_Title> Title;
    std::vector<XMLE_Abstract> Abstract;
    std::vector<XMLE_WCSFormat> WCSFormat;
    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Name" == elName) {
        return addXmlObj(Name);
      } else if ("Title" == elName) {
        return addXmlObj(Title);
      } else if ("Abstract" == elName) {
        return addXmlObj(Abstract);
      } else if ("WCSFormat" == elName) {
        return addXmlObj(WCSFormat);
      }
      return nullptr;
    }
  };

  struct XMLE_CacheDocs : CXMLObjectInterface {
    struct Cattr {
      std::string enabled, cachefile;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("enabled" == attrCfg.name) {
        attr.enabled = attrCfg.value;
        return true;
      } else if ("cachefile" == attrCfg.name) {
        attr.cachefile = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_WMSLayer : CXMLObjectInterface {
    struct Cattr {
      std::string service, layer, bgcolor, style;
      bool transparent;

      Cattr() {
        transparent = true;
        bgcolor = ("");
        style = ("");
      }
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("layer" == attrCfg.name) {
        attr.layer = attrCfg.value;
        return true;
      } else if ("service" == attrCfg.name) {
        attr.service = attrCfg.value;
        return true;
      } else if ("transparent" == attrCfg.name) {
        attr.transparent = parseBool(attrCfg);
        return true;
      } else if ("bgcolor" == attrCfg.name) {
        attr.bgcolor = attrCfg.value;
        return true;
      } else if ("style" == attrCfg.name) {
        attr.style = attrCfg.value;
        return true;
      }
      return false;
    }
  };
  struct XMLE_Position : CXMLObjectInterface {
    struct Cattr {
      std::string top, left, right, bottom;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("top" == attrCfg.name) {
        attr.top = attrCfg.value;
        return true;
      } else if ("left" == attrCfg.name) {
        attr.left = attrCfg.value;
        return true;
      } else if ("right" == attrCfg.name) {
        attr.right = attrCfg.value;
        return true;
      } else if ("bottom" == attrCfg.name) {
        attr.bottom = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Grid : CXMLObjectInterface {
    struct Cattr {
      std::string name, precision, resolution;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("name" == attrCfg.name) {
        attr.name = attrCfg.value;
        return true;
      } else if ("precision" == attrCfg.name) {
        attr.precision = attrCfg.value;
        return true;
      } else if ("resolution" == attrCfg.name) {
        attr.resolution = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_AdditionalLayer : CXMLObjectInterface {
    struct Cattr {
      std::string replace, style;
    } attr;
    bool addAttribute(const attribute &attrCfg) {
      if ("replace" == attrCfg.name) {
        attr.replace = attrCfg.value;
        return true;
      } else if ("style" == attrCfg.name) {
        attr.style = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Layer : CXMLObjectInterface {
    struct Cattr {
      std::string type, hidden;
      std::string enable_edr = "";
    } attr;

    std::vector<XMLE_Name> Name;
    std::vector<XMLE_Group> Group;
    std::vector<XMLE_Title> Title;
    std::vector<XMLE_Abstract> Abstract;

    std::vector<XMLE_DataBaseTable> DataBaseTable;
    std::vector<XMLE_Variable> Variable;
    std::vector<XMLE_FilePath> FilePath;
    std::vector<XMLE_TileSettings> TileSettings;
    std::vector<XMLE_DataReader> DataReader;
    std::vector<XMLE_Dimension> Dimension;
    std::vector<XMLE_Legend> Legend;
    std::vector<XMLE_Scale> Scale;
    std::vector<XMLE_Offset> Offset;
    std::vector<XMLE_Min> Min;
    std::vector<XMLE_Max> Max;
    std::vector<XMLE_Log> Log;
    std::vector<XMLE_ShadeInterval> ShadeInterval;
    std::vector<XMLE_ContourLine> ContourLine;
    std::vector<XMLE_ContourIntervalL> ContourIntervalL;
    std::vector<XMLE_ContourIntervalH> ContourIntervalH;
    std::vector<XMLE_SmoothingFilter> SmoothingFilter;
    std::vector<XMLE_ValueRange> ValueRange;
    std::vector<XMLE_ImageText> ImageText;
    std::vector<XMLE_LatLonBox> LatLonBox;
    std::vector<XMLE_Projection> Projection;
    std::vector<XMLE_Styles> Styles;
    std::vector<XMLE_RenderMethod> RenderMethod;
    std::vector<XMLE_MetadataURL> MetadataURL;
    std::vector<XMLE_Cache> Cache;
    std::vector<XMLE_WMSLayer> WMSLayer;
    std::vector<XMLE_DataPostProc> DataPostProc;
    std::vector<XMLE_Position> Position;
    std::vector<XMLE_WMSFormat> WMSFormat;
    std::vector<XMLE_Grid> Grid;
    std::vector<XMLE_AdditionalLayer> AdditionalLayer;
    std::vector<XMLE_FeatureInterval> FeatureInterval;

    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Name" == elName) {
        return addXmlObj(Name);
      } else if ("Group" == elName) {
        return addXmlObj(Group);
      } else if ("Title" == elName) {
        return addXmlObj(Title);
      } else if ("Abstract" == elName) {
        return addXmlObj(Abstract);
      } else if ("DataBaseTable" == elName) {
        return addXmlObj(DataBaseTable);
      } else if ("Variable" == elName) {
        return addXmlObj(Variable);
      } else if ("FilePath" == elName) {
        return addXmlObj(FilePath);
      } else if ("TileSettings" == elName) {
        return addXmlObj(TileSettings);
      } else if ("DataReader" == elName) {
        return addXmlObj(DataReader);
      } else if ("Dimension" == elName) {
        return addXmlObj(Dimension);
      } else if ("Legend" == elName) {
        return addXmlObj(Legend);
      } else if ("Scale" == elName) {
        return addXmlObj(Scale);
      } else if ("Offset" == elName) {
        return addXmlObj(Offset);
      } else if ("Min" == elName) {
        return addXmlObj(Min);
      } else if ("Max" == elName) {
        return addXmlObj(Max);
      } else if ("Log" == elName) {
        return addXmlObj(Log);
      } else if ("ShadeInterval" == elName) {
        return addXmlObj(ShadeInterval);
      } else if ("ContourLine" == elName) {
        return addXmlObj(ContourLine);
      } else if ("ContourIntervalL" == elName) {
        return addXmlObj(ContourIntervalL);
      } else if ("ContourIntervalH" == elName) {
        return addXmlObj(ContourIntervalH);
      } else if ("ValueRange" == elName) {
        return addXmlObj(ValueRange);
      } else if ("ImageText" == elName) {
        return addXmlObj(ImageText);
      } else if ("LatLonBox" == elName) {
        return addXmlObj(LatLonBox);
      } else if ("Projection" == elName) {
        return addXmlObj(Projection);
      } else if ("Styles" == elName) {
        return addXmlObj(Styles);
      } else if ("RenderMethod" == elName) {
        return addXmlObj(RenderMethod);
      } else if ("MetadataURL" == elName) {
        return addXmlObj(MetadataURL);
      } else if ("Cache" == elName) {
        return addXmlObj(Cache);
      } else if ("WMSLayer" == elName) {
        return addXmlObj(WMSLayer);
      } else if ("DataPostProc" == elName) {
        return addXmlObj(DataPostProc);
      } else if ("SmoothingFilter" == elName) {
        return addXmlObj(SmoothingFilter);
      } else if ("Position" == elName) {
        return addXmlObj(Position);
      } else if ("WMSFormat" == elName) {
        return addXmlObj(WMSFormat);
      } else if ("Grid" == elName) {
        return addXmlObj(Grid);
      } else if ("AdditionalLayer" == elName) {
        return addXmlObj(AdditionalLayer);
      } else if ("FeatureInterval" == elName) {
        return addXmlObj(FeatureInterval);
      }
      return nullptr;
    }
    bool addAttribute(const attribute &attrCfg) {
      if ("type" == attrCfg.name) {
        attr.type = attrCfg.value;
        return true;
      } else if ("hidden" == attrCfg.name) {
        attr.hidden = attrCfg.value;
        return true;
      } else if ("enable_edr" == attrCfg.name) {
        attr.enable_edr = attrCfg.value;
        return true;
      }
      return false;
    }
  };

  struct XMLE_Configuration : CXMLObjectInterface {
    std::vector<XMLE_Legend> Legend;
    std::vector<XMLE_WMS> WMS;
    std::vector<XMLE_WCS> WCS;
    std::vector<XMLE_OpenDAP> OpenDAP;
    std::vector<XMLE_Path> Path;
    std::vector<XMLE_TempDir> TempDir;
    std::vector<XMLE_OnlineResource> OnlineResource;
    std::vector<XMLE_DataBase> DataBase;
    std::vector<XMLE_Projection> Projection;
    std::vector<XMLE_Layer> Layer;
    std::vector<XMLE_Style> Style;
    std::vector<XMLE_AutoResource> AutoResource;
    std::vector<XMLE_Dataset> Dataset;
    std::vector<XMLE_S3Bucket> S3Bucket;
    std::vector<XMLE_S3BucketList> S3BucketList;
    std::vector<XMLE_Include> Include;
    std::vector<XMLE_Logging> Logging;
    std::vector<XMLE_Symbol> Symbol;
    std::vector<XMLE_Settings> Settings;
    std::vector<XMLE_Environment> Environment;

    CXMLObjectInterface *addElement(const std::string &elName) {
      if ("Legend" == elName) {
        return addXmlObj(Legend);
      } else if ("WMS" == elName) {
        return setXmlObj(WMS);
      } else if ("WCS" == elName) {
        return setXmlObj(WCS);
      } else if ("Path" == elName) {
        return addXmlObj(Path);
      } else if ("OpenDAP" == elName) {
        return addXmlObj(OpenDAP);
      } else if ("TempDir" == elName) {
        return addXmlObj(TempDir);
      } else if ("OnlineResource" == elName) {
        return addXmlObj(OnlineResource);
      } else if ("DataBase" == elName) {
        return addXmlObj(DataBase);
      } else if ("Projection" == elName) {
        return addXmlObj(Projection);
      } else if ("Layer" == elName) {
        return addXmlObj(Layer);
      } else if ("Style" == elName) {
        return addXmlObj(Style);
      } else if ("AutoResource" == elName) {
        return addXmlObj(AutoResource);
      } else if ("Dataset" == elName) {
        return addXmlObj(Dataset);
      } else if ("S3Bucket" == elName) {
        return addXmlObj(S3Bucket);
      } else if ("S3BucketList" == elName) {
        return addXmlObj(S3BucketList);
      } else if ("Include" == elName) {
        return addXmlObj(Include);
      } else if ("Logging" == elName) {
        return addXmlObj(Logging);
      } else if ("Symbol" == elName) {
        return addXmlObj(Symbol);
      } else if ("Settings" == elName) {
        return addXmlObj(Settings);
      } else if ("Environment" == elName) {
        return addXmlObj(Environment);
      }
      return nullptr;
    }
  };

  std::vector<XMLE_Configuration> Configuration;

  CXMLObjectInterface *addElement(const std::string &elName) {
    if ("Configuration" == elName) {
      return setXmlObj(Configuration);
    }
    return nullptr;
  }
};
#endif
