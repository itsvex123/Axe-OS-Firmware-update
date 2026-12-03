static void reset(void){memset(&state,0,sizeof(state));denied=mode=missing=begin_fail=write_fail=end_fail=boot_fail=abort_count=begin_count=end_count=boot_count=restarts=reset_www=rx_calls=rx_fail=rx_timeout=transient=0;written=0;}
int main(void){httpd_req_t req={3001};for(int scenario=0;scenario<14;scenario++){reset();req.content_len=3001;
 switch(scenario){case 0:break;case 1:transient=1;break;case 2:rx_fail=1;break;case 3:rx_timeout=1;break;case 4:write_fail=1;break;case 5:begin_fail=1;break;case 6:end_fail=1;break;case 7:boot_fail=1;break;case 8:req.content_len=0;break;case 9:req.content_len=4001;break;case 10:missing=1;break;case 11:denied=1;break;case 12:mode=WIFI_MODE_AP;break;case 13:read_duration_us=30000000;break;}
 POST_OTA_update(&req);
 if(scenario<2){assert(restarts==1&&reset_www==1&&boot_count==1&&end_count==1&&written==3001&&!abort_count);assert(!strcmp(state.SYSTEM_MODULE.firmware_update_status,"Rebooting..."));}
 else{assert(!restarts&&!reset_www&&!state.SYSTEM_MODULE.is_firmware_update);assert(abort_count==((scenario>=2&&scenario<=4)||scenario==13?1:0));if(scenario==3)assert(rx_calls==5);if(scenario==6)assert(!boot_count);if(scenario>=8&&scenario<13)assert(!begin_count);if(scenario==13)assert(!boot_count&&clock_us>=300000000&&written<3001);}}
 puts("PASS 14 OTA success/failure/timeout/disconnect/size/access scenarios");}
