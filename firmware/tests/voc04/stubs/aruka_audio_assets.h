#pragma once
#ifdef TEST_WITH_ASSET
// Two-sample WAV fixture for parser/Codec tests, not spoken dialogue.
static const uint8_t test_wav[] = {
    'R','I','F','F',40,0,0,0,'W','A','V','E',
    'f','m','t',' ',16,0,0,0,1,0,1,0,128,62,0,0,
    0,125,0,0,2,0,16,0,'d','a','t','a',4,0,0,0,1,0,255,255
};
#define ARUKA_ASSET_ask {"test_fixture.wav", test_wav, test_wav + sizeof(test_wav)}
#else
#define ARUKA_ASSET_ask {"ask.wav", NULL, NULL}
#endif
#define ARUKA_ASSET_thanks {"thanks.wav", NULL, NULL}
#define ARUKA_ASSET_next {"next.wav", NULL, NULL}
#define ARUKA_ASSET_last {"last.wav", NULL, NULL}
#define ARUKA_ASSET_reminder {"reminder.wav", NULL, NULL}
#define ARUKA_ASSET_repeat {"repeat.wav", NULL, NULL}
#define ARUKA_ASSET_wish_ready {"wish_ready.wav", NULL, NULL}
#define ARUKA_ASSET_wish_granted {"wish_granted.wav", NULL, NULL}
#define ARUKA_ASSET_satisfied {"satisfied.wav", NULL, NULL}
