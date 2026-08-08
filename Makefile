.PHONY: all test clean

all:
	$(MAKE) -C assignment-02 all

test:
	$(MAKE) -C assignment-02 test

clean:
	$(MAKE) -C assignment-02 clean
