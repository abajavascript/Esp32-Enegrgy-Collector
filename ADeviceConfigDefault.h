
const char * deviceConfigDefault = 
      "{"
          //Seconds between two readings of every device, 30..86400
          "\"pollInterval\" : 300,"
          //Seconds between two searches for new devices, 300..86400
          "\"scanInterval\" : 3600,"
          //Duration of one search in seconds, 3..30
          "\"scanDuration\" : 10,"
          //Bluetooth MACs of devices that do not advertise service 0xFFE0, see /sensors/{id}/scan. Up to 16
          "\"add\" : [],"
          //Bluetooth MACs of devices never to connect to. Up to 16
          "\"ignore\" : []"
      "}";
